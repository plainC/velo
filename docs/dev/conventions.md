<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Naming, terminology, include policy

## Naming Policy: `init` vs `create` vs `destroy`

Velo uses a consistent pattern for initialization and cleanup:

- **`create()`** — allocates memory AND initializes. Returns new instance (pointer).
  - Example: `velo_scheduler_create()` → `malloc()` + setup → returns `velo_scheduler_t*`
  - Caller owns the returned allocation; must `destroy()` when done.

- **`init()`** — initializes pre-allocated structure in place. No allocation, no return value.
  - Example: `velo_task_header_init(hdr, ...)` → setup of existing `hdr` (on stack or embedded)
  - Caller owns the memory before and after; no matching free needed.
  - Symmetric: if it didn't allocate, the corresponding `destroy()` doesn't deallocate either.

- **`destroy()`** — releases all resources. Frees if `create()` allocated; no-op on cleanup-only structures.
  - Example: `velo_scheduler_destroy(sched)` — frees the scheduler (allocated by `create`)
  - Example: `velo_task_mailbox_destroy(mbox)` — cleans up mailbox (was `init`'d, not allocated)
  - All `destroy()` functions are NULL-safe.

- **`release()`** — drops ONE reference to a refcounted object; when it was the
  last, runs the type's ONE teardown path and frees — except that a TASK's free
  is **deferred**: `velo_task_release` retires the header into the retiring
  thread's scheduler QSBR limbo, and the memory returns at a later slice
  boundary (or at `velo_scheduler_destroy`). That is what lets the shell's
  `kill`/`info` dereference a header they resolved through `g_velo_task_registry`
  without racing the owner's free. It protects the HEADER BLOCK only, and it
  relies on a contract nothing enforces mechanically: **a task's registry slot
  must be cleared before its last release.**
  - Example: `velo_task_release(task)` → last ref runs `velo_task_free` (mailbox
    drain/destroy, storage, free); `velo_future_release(f)` frees the cell.
  - `velo_ref_dec` itself FREES NOTHING and its return is `VELO_MUST_CHECK`
    (`-Werror=unused-result` on the library targets): a raw dec site must say
    what happens at zero. Never free a task any way but through
    `velo_task_release` — a bare `free()` on a messaging-tier task leaks its
    ring and storage (the closed #64 bare-free class).

This pattern aligns with:
- **C++ idiom**: constructors (init on existing mem) vs factories (allocate+construct)
- **RAII principle**: object lifetime matches allocation ownership
- **Caller clarity**: `create()` means "takes ownership of result", `init()` means "you own it already"

## One-TU fragments: `.inc` files

Splitting a large module defaults to a REAL split: a separate `.c` plus a
private seam header `<module>_internal.h` (the #855 pattern), with prefixed
names and prototypes.

An `.inc` fragment is the exception, for code that must stay ONE translation
unit (vm.c's dispatch loop and the file-scope helpers it inlines, generated
tables, X-macro bodies). A fragment:

- is named `<parent>_<area>.inc` and is included exactly once, by `<parent>.c`;
- opens with a comment naming the parent;
- carries a misuse guard, the parent defining the token before the include:
  `#ifndef VELO_<PARENT>_C_FRAGMENT` / `#error "include only from <parent>.c"`
  / `#endif`;
- has no include guard and is not listed in CMake sources;
- is never replaced by a `.h` holding static function bodies;
- when included at file scope next to another fragment, has a label comment above
  its `#include`: clang-format's include regrouping would otherwise sort
  adjacent fragment includes and reorder the definitions;
- is added to every gate that lists its parent by name (e.g.
  `tools/check_value_tag_reads.sh`, which refuses an unlisted `vm_*.inc`).

The gates see fragments: clang-tidy reports them through the parent TU
(`.clang-tidy` HeaderFilterRegex covers `src/velo/**/*.inc`), the comment,
file-size and mangle-joint gates scan `*.inc`, and `verify.sh` and the
pre-commit hook run clang-format on them (a fragment that sits inside a
function is listed in `.clang-format-ignore`). `*.gen.inc` is generated text
and is excluded from the tidy filter, formatting and the comment ratchet. A fragment edit takes the full tidy
gate (`--fast` cannot lint a fragment as its own TU).

## Terminology: Schedulers and OS Threads

In Velo, **one scheduler runs per OS thread** — they are inseparable. The term "scheduler" in this project refers to the `velo_scheduler_t` type: a single O(1) ready queue and task dispatcher bound to one OS thread.

In other systems, this is often called a "worker" or "worker thread". We use "scheduler" instead to emphasize that it's the core scheduling abstraction. Function names like `velo_worker_attach()` exist for backward compatibility but refer to the act of binding a scheduler to its OS thread.

Related names:
- `VELO_CONFIG_MAX_SCHEDULERS` — max number of OS threads/schedulers
- `g_velo_schedulers[]` — global array of scheduler pointers (one per thread)
- `velo_worker_attach()` — registers a scheduler to the calling OS thread
- `tl_velo_this_thread_scheduler_id` — thread-local scheduler ID

## Include Policy: "Include What You Use" + Keep Core Headers Light

All headers follow the IWYU (Include What You Use) principle:

**Every header must include all types and macros it directly uses.** Do not rely on transitive includes from other headers, even if they're currently guaranteed to be included. This ensures:
- Headers remain self-contained and can be included in any order
- Removing a header doesn't silently break other includes
- Dependencies are explicit and visible

**Example:**
```c
// ✓ Correct: engine.h includes what it uses
#include <stdbool.h>   // uses: bool
#include <stdint.h>    // uses: uint32_t
#include "scheduler.h" // uses: velo_scheduler_t

// ✗ Wrong: relying on scheduler.h for uint32_t
#include <stdbool.h>
#include "scheduler.h" // uint32_t comes transitively
```

### Core Headers Must Stay Light

Some headers are so fundamental that they're included by nearly everything. Keep these **LIGHT** to avoid compilation bloat:

| Header | Max Includes | Forbidden | Reason |
|--------|---|---|---|
| `macros.h` | `<stddef.h>`, `<stdint.h>` only | stdio, stdlib, string, pthread | Included by ~80% of files |
| `types.h` | lightweight only | stdio, stdlib, string, pthread | Included by many core files; use forward-decls |
| `task.h` | lightweight only | stdio, stdlib, string, pthread | Core task type; init/error funcs are in task.c |
| `scheduler.h` | only what used | unnecessary stdlib, atomic | Included by engine and tests |
| `config.h` | 0 system headers | everything | Pure constants only |

### Heavy Headers That Are OK

These can include heavy headers because they're used selectively:

| Header | Includes | Reason |
|--------|---|---|
| `log.h` | `<stdio.h>`, `<stdarg.h>` | Intentional isolation of I/O; only included for logging |
| `task_pipeline.c` | `<stdlib.h>`, `<string.h>` | Implementation file; includes are fine here |

**Header include guardrails:**
- **`macros.h`** — only `<stddef.h>`, `<stdint.h>` (already enforced)
- **`types.h`** — only standard type headers + `velo/config.h`, `velo/limits.h`, `velo/macros.h`, `velo/ref.h`, `velo/version.h` (ultra-light: `<stdint.h>` + `config.h`; supplies `velo_version_t` for the task-info records); forward-declare external utilities
- **`scheduler.h`** — include only what it directly uses: `<stdbool.h>`, `<stdint.h>`, and project headers it references
- **`task.h`** — only lightweight headers; non-hot-path functions in task.c
- **Source files (`.c`)** — include everything needed for implementation; transitive includes are acceptable since sources aren't included by others

### Inclusion Order (inside `.c` files)

Enforced by `.clang-format` (`IncludeBlocks: Regroup`) — run `clang-format -i`.
Three blank-line-separated groups, sorted alphabetically within each:
**(1) the matching header** (same stem as the `.c`, placed first to prove the
header is self-contained), **(2) C system headers**, **(3) other project
headers**. Files with no matching header (e.g. `main.c`) start at group 2.

