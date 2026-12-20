<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Modules

A **module** is a reusable, separately-authored namespace of **task factories**.
It is a *code provider*, not an owner: a task minted from a module is parented to
the **caller's** nursery, so ordinary structured-concurrency cancellation governs
its lifetime. A shared-service module (say, file storage) can therefore serve
unrelated callers A and B without their tasks sharing a fate — killing A cancels
exactly A's subtree, never B's, and never the module.

**Two meanings of "module".** This page is about ENGINE modules
(`velo_module_t`, `VELO_MODULE(...)`, `--emit-module`). A *language* module is
something else: one `.velo` file, imported by name (`import math`), and a
directory of them is a *package* (`import gpu.cuda`; docs/lang/README.md,
docs/packages-design.md). An `--emit-module` unit is built from one entry
file and the language modules it imports, merged.

This is backlog #8. Modules can be **statically linked** (compiled into the
binary, selected by a CMake option) or **dynamically loaded** at startup from
`.so`/`.dll` plugins (`dlopen`/`LoadLibrary`) behind the same manifest ABI — see
[Dynamic loading](#dynamic-loading) below.

## Authoring a module

A module source declares a manifest with `VELO_MODULE(...)` and provides one
factory per task. A factory allocates and initialises a concrete task and returns
its header (refcount 1), because a stackless coroutine carries its state in a concrete struct, not in a bare
`run_fn`.

```c
#include "velo/module.h"
#include "velo/task.h"

static velo_task_header_t *make_tick(const char *args) {
    (void)args;
    return velo_task_create(0x68 /* 'h' */, tick_run);
}

static const velo_module_task_t hello_tasks[] = {
    {"tick", make_tick},
};

VELO_MODULE(hello, 0, 1, 0, "hello", "Minimal example module",
            .module_init = hello_init,   /* optional: one-shot global setup */
            .module_fini = hello_fini,   /* optional: one-shot teardown     */
            .tasks = hello_tasks, .task_count = 1);
```

`VELO_MODULE(sym, maj, min, pat, name, desc, ...)` mirrors `VELO_TASK_INFO`: it
fills `struct_bytes` and the built-against `velo` version automatically and emits
the manifest as `velo_module_<sym>` (external linkage, so the registration table
can reference it). Optional fields — `.tasks`/`.task_count`, `.min_velo`,
`.module_init`/`.module_fini` — are trailing designated initialisers.

`module_init`/`module_fini` are for **module-global state only** (e.g. a shared
index), not for spawning long-lived tasks; they run once at startup and shutdown.

## Authoring a module IN VELO (`--emit-module`)

A module source can be **velo**, not C. `velo --emit-module <src.velo>` emits
exactly what `--emit-c` emits — the same native C, over the same runtime — plus
a factory that mints the program's entry task and the `VELO_MODULE` manifest
that names it. Nothing else in this document changes: the loader, the registry,
the ABI gates, `velo_module_make`/`_spawn` and the plugin path all see an
ordinary module, because that is literally what they get.

```python
# modules/vhello/vhello.velo
"""A shell command written in velo: greets, and counts to prove it computed."""

task total(n: int) -> int:
    """Sum 1..n — a helper, to show the module is a whole program, not a stub."""
    mut acc: int = 0
    for i in range(1, n + 1):
        acc += i
    return acc

task main() -> int:
    """Print the greeting the shell test pins, and return the sum as the result."""
    print("hello from a velo-written module")
    print("1..10 sums to", total(10))
    return 0
```

```sh
velo --emit-module modules/vhello/vhello.velo > vhello.c
```

**THE MODULE'S FIRST TASK IS `main`.** The file's entry point is the task the
factory mints, so the rule a reader already knows is the rule, and the module's
identity is the file's stem (`vhello.velo` → module `"vhello"`, manifest symbol
`velo_module_vhello`) — the same decision `velo_add_library()` made for
`--emit-lib`'s symbol prefix. The manifest names the task `"main"`, its velo
name:

```c
velo_task_header_t *t = velo_module_make("vhello", "main", NULL);
```

A consequence worth stating: the file **stays an ordinary velo program**.
`velo modules/vhello/vhello.velo` runs it and prints the same lines, so a
module can be developed and tested before it is ever packaged, and there is
nothing in it that only works once it has been.

### The entry's arguments: `main()`, `main(args: str)` or `main(args: List[str])`

An entry task takes **either nothing, a single `args: str`, or a single
`args: List[str]`**, and nothing else. Any other signature is a compile error
naming all three forms — in the shared checker, so both backends refuse the
same programs:

```python
task main(args: str) -> int:
    """Echo the caller's argument line."""
    print(f"[{args}]")
    return 0
```

`args` is **the caller's argument line**, and who the caller is depends on how
the file was run:

| Run as | `args: str` is | `args: List[str]` is | Example |
|---|---|---|---|
| a module command | the shell's line, **VERBATIM** — the rest of the typed line after a leading trim | the same line, **TOKENIZED** on runs of whitespace, no quoting | `vargs  a   b ` → `"a   b "` / `["a", "b"]` |
| a program (`velo x.velo …`, or the compiled binary) | the program's own arguments **JOINED** with single spaces | the program's own arguments, one element each — the OS already split them, so this is not a re-tokenize | `velo x.velo a b` → `"a b"` / `["a", "b"]` |

Both str renderings are "the caller's argument line", but **they are not the
same rendering and the distinction is deliberate**. The shell never split its
line for the `str` form — no tokenizer exists there, because a command owns
its own parsing — so that arm can hand over the exact bytes, internal spacing
included. A program's `str` line was already split, unquoted and expanded by
the shell before `exec`, so the process never saw it; that arm rebuilds one
from `argv` (the same recording `sys.args()` reads as a list, so the two
cannot disagree about what the program was run with). **That rebuild does not
round-trip** — `prog a  b` (unquoted, two spaces) and `prog "a b"` arrive as
*different* `argv`, two words against one, and both join back to the same
`"a b"`. The join reports WORDS, and what the shell did to produce them is not
recoverable afterwards. (It does not follow that quoting always erases a run:
`prog 'a  b'` is one word holding two spaces and joins to `"a  b"`.) If you
need the untouched text, only a caller that still has it can give it to you —
which is exactly what the module arm's `str` form is.

The `List[str]` form (gitea #125/#182/#286) reads the SAME two sources through
a THIRD rendering — words, not one joined/verbatim string — and the two
sources build that list two different ways, for the same reason the `str`
form's two arms differ: a program-mode entry already has a split `argv` from
the OS (`velo_os_argc`/`velo_os_argv`), so its arm just copies each element; a
module command has only the shell's one unsplit line, so its arm TOKENIZES it
(runs of ASCII whitespace collapse to one split point, leading/trailing
whitespace produces no empty token, and there is **no quoting** — `cmd "a b"`
is two tokens, `"a` and `b"`, not one). Neither `argv[0]` nor the
command/program name is ever an element — `args[0]` is the first actual
argument on both arms, the same convention Python's `sys.argv[1:]` gives a
script.

Both arms give the **empty string** (`str`) or the **empty list** (`List[str]`)
when there is nothing: a bare `vargs`, or a program run with no arguments.
`NULL` never reaches velo — the C-side `args` may be NULL and the factory
normalizes it, the same reading `echo` gives a bare `echo`.

`main()` is unchanged and remains the common case: a module whose entry takes
nothing simply ignores whatever line the shell passes, and the generated
factory says so (`(void)velo__args;`) rather than dropping it silently.

**Typed/scalar forms remain a recorded follow-up, not a gap being hidden**:
`main` parameters parsed straight into scalars (an `int` count, a `bool`
flag) would still need a design of their own — quoting rules, escapes, what
`--flags` mean — that goes beyond tokenizing into words. A command that wants
more than words (its own flag syntax) still parses/tokenizes `args` by hand,
the way `modules/cat/cat.velo` and its siblings do with the stdlib `argparse`
module.

### What the factory does, and what it deliberately does not

The generated factory is the driver's boot minus its last step: `calloc` the
entry task struct, initialise its header, mark it READY, return it. Everything
the task needs at run time — the arena, the file/chan/socket pools, the error
latch — is a member of that struct, created by the run_fn's prologue and freed
by its epilogue, so each minted instance is self-contained. What it does *not*
do is create a scheduler or an engine: **the caller's engine runs it**, which
is the module contract (a module is a code provider, not an owner). The
returned header has refcount 1 and is the caller's to destroy, exactly as
`velo_module_make` promises.

**The argument line CROSSES BY COPY**, and the lifetime rule is the reason.
`velo_module_make`'s `args` is **borrowed for that call only** — a caller may
hand over a pointer into a stack buffer that is dead before the minted task
ever runs — so a factory
that stored the pointer would have written a use-after-free that prints the
right answer whenever the stack happened not to have been reused. For a
`main(args: str)` entry the generated factory therefore copies the bytes into
**the task's own allocation** (one `calloc` sized `sizeof *t + n + 1`, the
copy laid out immediately after the struct), and the run_fn's prologue mints
the velo `str` from that copy into the task's arena. Sizing the allocation for
it, rather than taking a second `malloc`, is what makes the lifetime
unconditional: `free(task)` reclaims the copy on **every** destroy path,
including the ones that never run the body and so never reach the task's
terminate label.

### A `main` that parks

A `main` that spawns, awaits, sleeps, or waits on a channel or socket lowers to
a state machine and the factory mints it like any other: the arena and pools
are still members of the struct, every live instance has its own, and a Domain
owner gets the messaging tier. It needs an engine to resume it, so the host
runs it there, with `velo_module_spawn` under a nursery. It declares `VELO_TASK_FLAG_SUSPENDS`, which is how the shell's
synchronous `run` seam refuses it by name: a module stage's thread has no
engine and nothing to park on.

Its `print` goes to the running thread's print stream, which is `stdout` unless
that thread's host installed another. A child placed on another core prints to
that core's stream, not the parent's (per-task stdio is gitea #909).

One shape is refused by name: a parking entry, or a second entry of any kind,
in a program using `Emit`. The Emit host is one per unit and overlapping
instances would share it.

### Several tasks in one module: `@module_task`

`main` is always an entry. `@module_task` makes another one:

```velo
@module_task
task count(args: List[str]) -> int:
    """Print how many words the caller passed."""
    print(len(args))
    return 0
```

```c
velo_task_header_t *t = velo_module_make("vkit", "count", "a b c");
```

The lookup key is the velo name. **An entry is `main`'s peer, and follows its
rules:** no parameters, `args: str` or `args: List[str]`; a return that can
escape; and it is never called, spawned or used as a value, on either backend,
so move shared work into a helper task. It may be sync or may park, and each
instance has its own arena and pools. A file with `@module_task` still needs a
`main` and stays an ordinary program: the VM and `--emit-c` run `main` and treat
a marked task as one nothing calls. So a marked task lowers by a plain task's
rules there: a sync one calling `set_priority` declines under `--emit-c`.

The checker refuses it on `main`, a private `_name`, a generic, a generator, a
body-less task, an `@export`, a `@macro`, and a task in an imported file: only the packaged
file's own tasks are entries. A decorator on a method is a parse error.

An entry's C names are `<prefix><name>_run` and `<prefix><name>_task_t`, so a
task in the same file spelled that way is refused by name.

### What v1 refuses, each by name

- **An `@export` in the same file.** `--emit-lib` is the other packaging: a C
  function the host calls, with a `<stem>_init`/`_fini` boot owning ONE arena
  and ONE set of pools for the whole library. Beside a factory whose every
  instance creates its own, that is two lifetimes for one set of resources.
  Split the file, or pick a mode.
- **No `main`** — refused by the entry rule `--emit-c` already has, not by a
  second copy of it.

Left for later, recorded rather than smuggled: **typed factory arguments** —
the string and tokenized-list arms above are both built (gitea #125/#286; see
"The entry's arguments" above), but scalars parsed from words (an `int`
count, a `bool` flag) are not, and they need a parsing design of their own,
not a tokenizer; the manifest's typed channel (`argv_tasks` /
`velo_module_task_argv_fn_t`, dispatched by `velo_module_spawn_v`) is already
there to carry them when it exists.

## How a module task ended

Every instance of a generated task carries a `velo_module_result_t`, filled as
the last thing it does:

| Field | Meaning |
|---|---|
| `struct_bytes` | how much of the record this module knew; the record is append-only |
| `status` | 0 for success. `main`'s `int` return; 1 for a fault, an error half or a cancel; 0 for any other return type |
| `fault` | the runtime fault's `velo_error_code_t`, or 0 |
| `text` | what went wrong, or `""`; at most `VELO_MODULE_RESULT_TEXT_MAX` bytes, cut to fit, possibly mid-character; an error's own `__str__` may hold newlines |

The record lives in the task because a manifest is shared and a result is not.
The manifest carries the reader (`.task_result`), which answers NULL until the
task has finished and then a pointer valid until its last release. Callers go
through one function:

```c
const velo_module_result_t *r;
int rc = velo_module_task_result("mymod", task, &r);
/* 1 finished; 0 still running; negative: unknown module, or no channel */
```

A shell row that runs through `velo_apps_module_command_report` prints a
failed task's `text` on `out`. Every `run_velo_command` row does. A plain
non-zero return prints nothing more: the command has already said why, and the
status stays available to a caller of `velo_apps_module_command_run_result`.
`velo_apps_module_command_run` stays silent, for callers with their own
protocol such as `dbg` and `dap`.

**A poller needs its own way out.** 0 means no result yet, and one may never
come: a task torn down at shutdown without running reads 0 for good. The reader
takes the record safely from any thread, but the registry lookup is not
synchronised, so nothing may be registering at the same time. The shell's
`spawn`/`poll_result` arm for a module task is not built; a row's poller would
be a few lines over this function.

**Modules built earlier need no change.** A manifest's `struct_bytes` stops
short of `task_result`, so it registers as before and reads as "no result
channel". Rebuilding gains the channel. A hand-written C module opts in by
embedding a `velo_module_result_cell_t`, setting `struct_bytes`, calling `velo_module_result_publish`
as its last store, and naming a reader in `VELO_MODULE(...)`.

A task's text and status are not yet a language surface: a `main` cannot return
a `str`, and `print` remains the way to produce output.

## Building a velo module

Three spellings, and which one you can use is decided by one question — *is the
module linked into the binary that compiles it?*

```sh
# In tree, as a loadable plugin. No link edge, so nothing to bootstrap.
cmake -B build -DVELO_PLUGINS=vhello && cmake --build build
./build/src/velo --plugin-dir build/src

# In tree, statically linked — needs a velo built EARLIER (see below).
cmake -B build -DVELO_MODULES=vhello -DVELO_EXECUTABLE=/path/to/a/velo

# Out of tree, or for a test: cmake/VeloModule.cmake
velo_add_module(vhello_velo path/to/vhello.velo)
target_link_libraries(app PRIVATE vhello_velo)
```

`modules/<name>/<name>.velo` is a **drop-in for `modules/<name>/<name>.c`**:
both `VELO_MODULES` and `VELO_PLUGINS` accept either, and the generated static
registration unit needs no arm for the velo one because it knows only the
symbol `velo_module_<name>`, which `VELO_MODULE` emits identically from both.
A directory holding *both* files is refused — one module, one source.

**THE STATIC ARM IN THIS TREE IS A BOOTSTRAP CYCLE, and the refusal says so.**
`VELO_MODULES` links the module into the `velo` binary, and a velo-written
module has to be emitted *by* that binary: `velo_modules` depends on `velo`
depends on `velo_modules`. CMake detects the cycle and will not generate. It is
a property of **this tree only** — a downstream host's executable links
`velo_add_module()`'s target while the compiler is a different binary, and the
plugin arm has no link edge at all — so the in-tree escape is to point the emit
at a velo built earlier: `-DVELO_EXECUTABLE=<path>` cuts the edge that closes
the loop, and the module is then genuinely compiled into the new binary and
registered by `velo_modules_register_static()` at startup.

`velo_add_module()` mirrors `velo_add_library()` (EMB2) and carries its two
dependency edges for its reasons: on the **source**, so editing the `.velo`
re-emits, and on the **compiler**, so a codegen fix re-emits too — a generated
unit nothing re-runs is a module still carrying the bug under a green ladder.

## Enabling a module in the build

Modules live at `modules/<name>/<name>.c`. Select them with the `VELO_MODULES`
CMake option (a semicolon-separated list); CMake builds the chosen sources into
`velo_modules` and generates the registration unit that registers each manifest:

```sh
cmake -B build -DVELO_MODULES=hello
cmake --build build
```

A stock build (`VELO_MODULES` empty) links no modules. At startup `main.c` calls
`velo_modules_register_static()` then `velo_module_init_all()`; at shutdown,
`velo_module_fini_all()`.

## Using a module at runtime

```c
/* From inside a task's run_fn, owning the instance under your nursery: */
velo_module_spawn(&my_nursery, "hello", "tick", args);

/* Or mint a bare instance and own it yourself: */
velo_task_header_t *t = velo_module_make("hello", "tick", args);
```

`velo_module_spawn` hands the freshly-minted task to *your* nursery via
`velo__nursery_spawn`, so `velo_nursery_cancel` (e.g. when your task is killed)
cancels it. The registry lookup is the authorisation — capability gating is a
future milestone (#18), so milestone-1 modules run with full ambient authority.

## Version negotiation

The manifest carries `own` (the module's version), the built-against `velo`
version, and a `min_velo` floor. `velo_module_register` rejects a module whose
`min_velo` exceeds the runtime (reusing the same lexicographic check as
`velo_task_abi_compatible`). The `struct_bytes` check is a **lower bound**, not
an exact match: the manifest is append-only POD, so a plugin is accepted as long
as its `struct_bytes` is at least large enough to cover every field the runtime
reads (through `task_count`, the last field touched). A plugin built against an
older header simply lacks trailing fields the runtime would read; one built
against a newer header carries extra trailing fields the runtime ignores — and
the runtime never reads past `struct_bytes`. A `0.0.0` floor accepts any runtime.

## Dynamic loading

A module source can also be compiled as a **loadable plugin** (a `.so`/`.dll`)
and loaded at startup, instead of (or in addition to) being statically linked.
The same `modules/<name>/<name>.c` works both ways — select it as a plugin with
the `VELO_PLUGINS` CMake option (distinct from `VELO_MODULES`):

```sh
cmake -B build -DVELO_PLUGINS=hello
cmake --build build          # produces libvelo_plugin_hello.so
./build/src/velo --plugin-dir build/src   # or env VELO_PLUGIN_DIR
```

`--plugin-dir <dir>` scans the directory for files ending in the platform shared
object suffix (`.so` / `.dll`), in sorted order, and loads each: `dlopen`, resolve
the fixed entry point, register the manifest, then run init hooks. Loading happens
*after* static registration and *before* `velo_module_init_all`, so a dynamic
module whose name duplicates an already-registered one is skipped. A file that
cannot be opened, lacks the entry point, or whose manifest is rejected is logged
and skipped — never fatal.

**Entry-point contract.** When built with `VELO_MODULE_SHARED` (set by the plugin
CMake target), `VELO_MODULE(...)` additionally emits a fixed exported function
`const velo_module_manifest_t *velo_module_entry(void)` that the loader resolves
by name. A loadable shared object therefore contains **exactly one** `VELO_MODULE`
(two would doubly define `velo_module_entry` → a link error). Static translation
units may still declare several modules.

**Host export requirement.** A plugin does not link `velo_core`; its `velo_*`
references resolve against the host executable, which must export them. The `velo`
target sets CMake's `ENABLE_EXPORTS` (→ `-rdynamic` on GNU/Clang, an import
library on MinGW) for this. A test or embedder that dlopens plugins needs the same.
What the host exports is the runtime's `velo_*` surface and `VELO_HOST_EXPORT` names:
the compiler's own targets are hidden, so a plugin cannot call into `velo_lang`
(`docs/dev/architecture-layers.md#what-the-executable-exports`).

**Lifetime.** Plugins live for the whole process — there is no runtime unload and
no usage refcount. A single `velo_module_unload_all()` runs at shutdown, *after*
`velo_module_fini_all` (the fini hooks live in the plugin image and must run while
it is still mapped) and before logging is torn down.

**Platform.** Loadable plugins are POSIX-only; the dynlib shim (`dynlib.c`) and
the directory scanner (`module_loader.c`) compile on Windows too (so the path
stays warm), but PE/COFF cannot leave the plugin's host imports undefined, so the
loadable `.so`/`.dll` build and its dlopen test are skipped on Windows.

## A module task as a SHELL COMMAND

**How it works now** (`docs/shell.md`, *The command table*). The command table
is `modules/shell/vsh.velo`'s; a module command is a row there whose body is
the module's `main`, and `k_stage_modules` in `src/velo/apps/builtins.c` names
its manifest. A line runs it as a stage, on a thread of its own with the stage's
slots (`velo/apps/module_stage.h`); `velo_apps_builtin_run` runs it on the
calling thread into a stream, for a C caller. Both go through the bridge below.
What follows records how the bridge came to be: it describes the C shell's
command table, which `vsh.velo`'s replaced.

This is what EMB3 exists for: the C shell dispatched against a caller-owned
command table and named no concrete command, so a velo-written command could
join it and the shell rewrite could proceed one command at a time, from the
inside.

The two surfaces almost meet already, and the census is worth stating because
one half needed nothing at all:

- `velo_shell_command_t::spawn` and `velo_module_task_fn_t` are the **same
  signature** — `velo_task_header_t *(*)(const char *)` — so a module factory
  can be a command's spawn arm verbatim. (v1 does not use it: the interactive
  REPL is the only dispatcher that consults `spawn`, and driving a job to
  completion needs a result channel the manifest has not got. See "Not yet".)
- `velo_shell_command_t::run` is **synchronous**, and it is the arm every
  dispatcher calls — `velo_shell_run_command`, and therefore the client/server
  too. A manifest has no synchronous entry, so that is
  the one missing piece.

It is supplied by the apps layer, not the shell:
`velo_apps_module_command_run(module, task, out, args)`
(`velo/apps/module_command.h`) mints the task and runs it to completion on the
calling thread. There is no engine in that path on purpose — a module stage's
thread has none — which is exactly why it refuses a task that declares it
suspends.

A host adds the command with one table row and a four-line thunk. Nothing in
the shell changes:

```c
static bool
vhello_run(FILE *out, uint32_t num_schedulers, const char *args)
{
    (void)num_schedulers;
    return velo_apps_module_command_run("vhello", "main", out, args);
}

static const velo_shell_command_t commands[] = {
    {"vhello", NULL, "vhello", "A shell command written in velo", vhello_run,
     NULL, NULL, NULL},
};
```

**Where the output goes (EMB4).** The velo program's `print` writes to the
`FILE *out` the handler was given — the same stream every C builtin
`fprintf`s to. `velo_apps_module_command_run` installs it as the calling
thread's **print stream** (`velo/lang/print_stream.h`) for the duration of the
drive and restores the previous one afterwards; both backends resolve `print`
through that slot, so the VM and the emitted C cannot disagree about where a
captured program's output went.

That is what makes a velo-written command a *shell command*. It is not merely
tidier than the v1 behaviour (output on stdout): the real client/server shell —
which POSIX `--shell` always forks — runs every command into an
`open_memstream` and ships the captured bytes over AF_UNIX, so a command that
printed to stdout produced an **empty response frame** while its text appeared
on the server's console, where the client could never see it.

Four properties, each pinned in `tests/integration/test_shell_velo_command.c`:

- **The bytes are copied, never aliased.** The write puts them in the caller's
  stream; no pointer into the task's arena or string pool crosses the boundary,
  and the arena is freed as the task terminates a few instructions later. The
  `str`-ownership question EMB1 deferred does not arise, because nothing
  returns a `str`.
- **`print(x, file=f)` is not redirected.** It names a destination the program
  chose, exactly as `fprintf(fp, …)` does in C — a shell redirecting a
  command's standard output does not redirect the files it opens. Nor is
  anything an `@extern` C function prints; that was never velo's stream.
  (`emit_module/vprobe.velo` prints one line each way, and
  `test_file_keyword_is_not_redirected` asserts both directions: the file line
  is in the file and *not* in the handler's stream, and vice versa.)
- **A fault mid-command keeps what it already printed.** The bytes are in `out`
  the moment the write returns, and the fault itself crosses in the task's
  result slot (see "How a module task ended").
- **The stream is per-thread.** A shell may serve commands on more than one
  engine thread, and one process-wide stream would cross two concurrent
  captures over; the client/server case runs its command on a *spawned* engine
  thread, so it passes only if the stream follows the thread that drives the
  task. The caveat: a task that moved its work to another thread would print to
  *that* thread's stream. It cannot arise on this path, which refuses a
  task that suspends; see "A `main` that parks" for the engine path.

A standalone program is unchanged: with nothing installed the print stream *is*
`stdout`, so `velo prog.velo` and any plain `--emit-c` binary behave exactly as
before.

### `echo` — the worked example, and the first C body retired

`vhello` above stays the **minimal template**: the smallest thing that is a
velo-written command, owned by a test, registered by that test. `echo` is the
**worked example** — a builtin of the real shell whose C body was deleted, in
the real binary, with no test changed. It is the shell rewrite's first actual
step rather than a demonstration that one is possible.

The whole implementation is `modules/echo/echo.velo`:

```velo
task main(args: str) -> int:
    """Echo the line the shell passed, with one trailing newline."""
    print(args)
    return 0
```

That is the C semantics exactly — the args line verbatim, no tokenization,
internal spacing preserved, one trailing newline, and one blank line for a bare
`echo` — because `print` of a `str` is precisely that. What remains in
`src/velo/apps/builtins.c` is the table row's metadata and the thunk:

```c
extern const velo_module_manifest_t velo_module_echo;

static bool
cmd_echo(FILE *out, uint32_t num_schedulers, const char *args)
{
    return run_velo_command("echo", &velo_module_echo, out, num_schedulers,
                            args);
}
```

`run_velo_command` is the find-then-register-then-run dance below, factored to
one copy when `version` became the second such command (slice 2). It was inline
here while there was one caller; a second inline copy of a registration
protocol is exactly what drifts. Since D0 slice 1 it also installs and restores
the COMMAND CONTEXT (`num_schedulers`, `velo/lang/command_ctx.h`) around the
run, which is why the thunk forwards a parameter it used to `(void)`: that
datum exists only here — `velo_apps_module_command_run` is a general
module-to-command bridge whose other callers have no shell dispatch at all.

**Metadata stays C-side.** `{"echo", NULL, "echo <text>", "Echo the text back",
cmd_echo}` is unchanged, character for character. The command table is the
*shell's* data structure — `help` is generated from it, and it must be readable
without minting a task — so the name, alias, usage and summary belong to the
host. A `@module` decorator that let the `.velo` file declare them is recorded
as follow-up work, not smuggled in here.

**Registration is on first use**, in the thunk. Registration here is an
explicit build-time table (`velo_modules_register_static`, generated from
`VELO_MODULES`) and the registry has no self-registration hook, so a module
cannot put itself in it; and doing it in `main.c` would leave every consumer of
`velo_apps_builtins[]` that is *not* the executable — the integration shell
tests — dispatching `echo` into an unregistered
module. The find-then-register keeps the table self-sufficient, which is the
property the apps layer already promises.

The one thing that seam gives up is `velo_module_init_all`: `main.c` runs it
once, in registration order, and a module registered lazily has already missed
it — so it gets neither `module_init` nor `module_fini`. That is unobservable
only because `--emit-module` emits **neither hook**. A generated module that
ever gains one must move to eager registration.

### `version` — the second body retired, and the stdlib addition it forced

`version` (shell-rewrite slice 2) is the same motion with one difference worth
the section: **a velo program cannot read a C macro.** The retired body was

```c
fprintf(out, "Velo version %s\n", VELO_VERSION);
```

and `VELO_VERSION` (`velo/config.h`) is invisible to velo source. So the port
came with an honest stdlib addition rather than a workaround — `velo.core.version()`
(`src/velo/lang/stdlib/velo/core.velo`), a module-scoped native returning the
version string:

```velo
from velo.core import version

task main() -> int:
    """Print `Velo version <x.y.z>`, exactly as the retired C body did."""
    print("Velo version " + version())
    return 0
```

`main()` takes **no** parameter, and that is the port of the C body's
`(void)args`: the entry's signature says this command has no operands, so
`version foo` prints the version line exactly as it did before.

**The version has one source, and that is the whole risk this port carried.**
The registry row's C function (`velo_velolang_version`) and the VM's `fn` read
the SAME static object, built from the ONE spelling of `VELO_VERSION` in
`src/velo/lang/velolang.c` — see `include/velo/lang/velolang.h` for why a `str`
needs a shim where the `velo` module's older bool-in/bool-out rows name their C
API directly. A second spelling per backend is the shape that could report two
different versions, and there is no second spelling **of the constant**.

The *line* is a different matter, and saying so is the honest scope of that
claim: `velo --version` (`src/velo/main.c`) formats `"Velo version %s\n"` in C
and this command formats it in velo, so the FORMAT has two copies in two
languages. Both are now pinned — `cli_version_flag` in the system runner, and
the byte-exact tests below — but nothing makes them one copy. A
`@module`-declared command surface (see "Not yet") is where that would be
fixed; it is pre-existing duplication, not something this port introduced.

A consequence worth naming: because both backends read one object, a
**codegen-parity case cannot catch a wrong answer here** — they would agree on
it. That is the same posture the `bits` module and the DEFERRED gate record,
and the pin is an absolute expectation instead, **once per backend**.
`test_shell_version_to_buffer` compares the shell's bytes against
`"Velo version " VELO_VERSION "\n"`, built from the macro itself — that covers
the **C backend**, because the command runs as a module and the generated C
calls `velo_velolang_version()` directly. The **VM's** arm needs its own pin
for exactly that reason, and `test_vm_velo_version` (the `velo_version` case in
`tests/lang_cases/vm.velo`) is it. A review found the gap by planting a
hard-coded `"9.9.9"` in `nat_velo_version` and watching the whole suite —
every ASan gate included — stay green; nothing else in the tree calls
`version()` at all. **One object is not one test.**

It is also the **first module native whose return is a `str`**. Nothing about
the checker or the emitter needed changing — `VELO_NAT_RET_STR` was already a
row kind and the C backend already emits a direct call — but the C function has
to return the backend's `str` representation (`velo_cgstr *`), which the VM's
does not hold. Two representations, one object; `velolang.h` carries the
reasoning.

### `ps` — the third body retired, and the surface it had to wait for

`ps` is the port that could not be "the same statements in velo", and the "Not
yet" entry below records the three reasons in full. What it needed was a
task-enumeration SURFACE, which is D0 slice 1 of the debugger core
(`docs/debugger-core.md`): a C cursor over the existing scheduler report
protocol (`include/velo/debug.h`), a `debug` stdlib module over that, and a
per-thread command-context slot for `num_schedulers`.

```velo
from debug import num_schedulers, scheduler_ready_count
from debug import tasks_request, tasks_id, tasks_state
```

**The surface is the DEBUGGER's, not `ps`'s**, and that is the point of having
waited. `ps` prints a subset of what a debugger's thread list wants; the missing
column — a task NAME — is missing for both, and DEC-D0-ENUM ruled it a later
per-id request rather than a seventh report column, because the report
protocol's whole safety argument is "six scalars and no pointer". So the module
is `debug`, the rows are `tasks_*`, and D2's debuggee picker reads them
unchanged.

**Byte-identity is the definition of done**, not "looks like a listing", and it
had to be tested as such: the pre-existing coverage greps for `SID`, `STAT` and
an `<id> J` row, all of which a body with the wrong column widths or a dropped
"no answer" line passes.
`tests/integration/test_shell_ps_velo.c` plants a known task set, dispatches
`ps` from inside a slice (which is where a command really runs, and the only
arrangement in which the report is collected inline and therefore
deterministic), and compares the whole stream against an expectation built from
the retired C body's own `fprintf` format strings.

**Padding is two loops, because velo has no formatted-width printing.**
`rjust`/`ljust` in `modules/ps/ps.velo` are exactly what `%5s` and `%-4s`
contributed and nothing more — including the trailing spaces `%-4s` leaves,
which are real bytes of the output.

### `date` and `uptime` — TIME-DEPENDENT output, and one new core reader

Gitea #57. Both are `main()`-with-no-parameter commands on the `version`/`ps`
terms — arguments ignored, no per-command state — and both needed no argument
handling because neither has an operand to take.

**`date` needed no new surface at all.** The stdlib `datetime` module already
binds the real-time clock (`datetime.now()`, an `@native` row over
`velo/timer.h`) and returns a
naive UTC `DateTime` with plain int Y/M/D/H/M/S fields, so `modules/date/date.velo`
is `from datetime import now` plus two padding helpers and one `print`.
`isoformat()` was considered and rejected: it grows a `.ffffff` field only
when the microsecond happens to be nonzero, which is a shape that looks
non-deterministic to a test even though the underlying value is not — printing
the fields directly gives one fixed shape, `"YYYY-MM-DD HH:MM:SS UTC"`,
always.

**`uptime` needed exactly one new core reader**, following D0 slice 1's shape
for `ps` to the letter: CORE OWNS THE TIMESTAMP —
`velo_init` (`src/velo/core/engine.c`) stamps a monotonic `g_velo_start_ns` on
every runtime generation, and `velo_engine_uptime_ns()` (`include/velo/engine.h`)
subtracts it from `velo_clock_now_ns()` — and THE DEBUG SURFACE WRAPS IT:
`velo_debug_uptime_ns()` (`include/velo/debug.h`) is a thin pass-through, the
same shape `velo_debug_scheduler_ready_count` already has over the scheduler,
reached from velo as `debug.uptime_ns()` (nanoseconds, matching `tasks_cpu_ns`'s
unit — `modules/uptime/uptime.velo` divides for its "up H:MM:SS" display, as
`ps` already divides CPU time for its column).

**Neither output has a byte-exact pin, and that is by construction, not a
gap.** `emit_deterministic` still checks the EMITTED C — which is deterministic,
since no timestamp reaches codegen, only a native call to `now()`/`uptime_ns()`
— but the system-runner rows for `date`/`uptime` assert the SHAPE only (a
fixed-width regex), the way a wall-clock-dependent test must.

**The helper-name collision this port had to dodge**: every linked
module's emitted unit (docs/two-stage-build.md) links into ONE binary with no module
namespacing on a plain task's emitted C symbol (`velo_user_<name>`, global).
`ps.velo` already owns `rjust`/`ljust` and `dbg.velo` already owns
`pad_left`/`pad_right`, so `date.velo`/`uptime.velo` name theirs
`date_pad2`/`date_pad4`/`uptime_pad2` rather than risk a duplicate-symbol link
failure a future module could trip on again.

### `ping` — a TCP connect probe, not ICMP

Gitea #57's PING slice. Before writing a line of it, the slice censused the
language's whole socket surface (`connect`/`listen`/`accept`/`sock_send`/
`sock_recv`, `src/velo/lang/native.c`'s `nat_connect`/`nat_listen`, gated for
both backends in `typecheck.c` and for the C backend in `codegen_gate.c`/
`codegen.c`, transported by `src/velo/core/ipc.c`'s `velo_ipc_connect_tcp` —
POSIX `getaddrinfo` + `connect(2)`) and found no raw socket (real ICMP needs
one, plus `CAP_NET_RAW`) and no process-spawn surface anywhere in the
language or stdlib to shell out to `/bin/ping` instead. So `ping <host>
<port>` is a **TCP connect probe** — open, time it, close — the honest thing
buildable with what the language actually has, in the spirit of `nc -z`
rather than ICMP echo.

**No new core surface was needed.** `connect(host, port)` already returns
`Socket ! IoError` on both backends, and `debug.uptime_ns()` (the same
monotonic reader `uptime` wraps) is exactly the right clock for a round-trip
timer: immune to a wall-clock step, unlike `datetime.now()`.

**`connect()` is synchronous and non-parking on both backends** — a plain
blocking `connect(2)` inside `velo_ipc_connect_tcp`, with no io-wait flag set
— so `modules/ping/ping.velo`'s `main(args: str)` passes
`module_command.c`'s park guard exactly as `date`/`uptime` do, and a refused
or unreachable peer simply blocks the calling thread for the connect
attempt, precisely as real ping blocks its caller.

**Argument parsing is hand-rolled**, the same reasoning `dbg.velo`'s
`parse_index` gives: `int(s)` is fallible (`int ! ValueError`), and the
honest answer to a bad port is a usage line, not a task fault a module
command would swallow into a truncated reply. `ping_parse_port` (not
`parse_port`) dodges the same helper-name collision `date`/`uptime` dodged
below.

**No byte-exact pin, same reasoning as `date`/`uptime`.** The system-runner
pins the SHAPE for a connection that fails deterministically (an unused
localhost port refuses immediately, so `shell_ping_refused` needs no
network) and the USAGE line (`shell_ping_usage`, no args); a real successful
round trip against a live listener was hand-verified and is recorded in the
slice's report rather than automated.

### `ls` — directory listing, and the readdir surface it had to wait for

Backlog #80 slice 80-3, on the `ps` precedent's own shape: a `@native` row
cannot return a `List[str]`, so listing a directory needed a **cursor**, not
a list — `path.dir_request(s)` / `dir_name(i)` / `dir_is_dir(i)` /
`dir_truncated()` (`src/velo/lang/stdlib/path.velo`), latched exactly the
way `debug.tasks_*` and `debug.array_*` are. `modules/ls/ls.velo` is the
whole command: a `main(args: str) -> int` that resolves `args` (or `"."` with
none) through the cursor, insertion-sorts the rows by name, and prints one
per line with a trailing `/` on a directory.

**The new CORE surface is `velo_file_readdir_rooted`**
(`include/velo/file.h`/`src/velo/core/file.c`), and it is
POLICY-FOLLOWING FROM BIRTH by REUSE, not by re-deriving the check: the
POSIX arm calls the exact same `velo_file_root_open` chokepoint
`velo_file_reader_open` calls, with `O_DIRECTORY`, then `fdopendir`s the
already-safe fd — so a `--file-root` sandbox gets the SAME tiered
enforcement for a directory open that it gets for a file one (kernel
`openat2`/`RESOLVE_BENEATH` with no TOCTOU window, or the portable
resolve-then-prefix-check fallback). This is NOT the AF_UNIX case
(`docs/file-root.md`'s 80-2 section, which found no beneath-root primitive
for `bind`/`connect` at all): a directory OPEN has one, so slice 80-3 is
back to the file-open posture rather than a permanent, weaker one. The
Windows arm has no such primitive either way and resolves through
`velo_file_root_resolve_path` first, exactly like the AF_UNIX wrappers do.

**The type marker never resolves a symlink**, deliberately narrower than
the leaf-escape check above: `is_dir` reads the directory ENTRY's own
reported type (POSIX `d_type`, never a `stat()`; Windows'
reparse-point-inclusive `dwFileAttributes`, never a chase through it).
Without this, a symlink planted inside the root pointing at a directory
OUTSIDE it would let a sandboxed program learn "that path exists and is a
directory" merely by listing what it sits in, with no open of its own —
narrower than the leaf-escape case, but the same class of leak.

**The cursor's own latch is a FIXED per-thread buffer**, not a
lazily-allocated one, for the same reason `debug.tasks_*`'s header gives:
C11 has no portable thread-local destructor, so anything allocated there
would be a real, LSan-visible leak at thread exit. The directory READ
itself is not artificially bounded that way — `velo_file_readdir_rooted`
returns a normal heap-allocated, dynamically-sized listing — but
`dir_request` copies it into the fixed latch and frees it INSIDE THE SAME
CALL, so nothing dynamically allocated is ever held across a native call;
a directory with more entries than the latch holds is TRUNCATED, never
overflowed, and `dir_truncated()` says how many more (the same
"a count, never a silent drop" contract `tasks_truncated()` documents).

**`dir_name` is `path`'s first str-RETURNING row**, on `debug.frame_name`'s
exact two-symbol shape: `velo_pathlang_dir_name` (mints a `velo_cgstr` in
the caller's arena — what the C backend calls) and
`velo_pathlang_dir_name_bytes` (the VM's borrowed bytes+len arm, copied into
its own pool by the native wrapper). Both backends reach the SAME C either
way, so a language-level parity case cannot catch a divergence here —
`tests/unit/test_pathlang_dir.c` pins the two symbols' agreement directly,
the same way `test_lang_debug.c` pins `frame_name`'s.

**A hand-rolled insertion sort, not `sort.sorted`.** The stdlib generic
could not be instantiated at a struct type DECLARED IN THE CALLING MODULE —
`unknown type 'DirRow'` from `sort.velo`'s own scope, probed live — a
cross-module generics gap this slice did not fix. A directory's entry count
is small enough in practice that O(n²) costs nothing real.

**`ls` with no argument lists the session cwd** (backlog #80 slice 80-4,
below): `path.cwd_get()`, always `"."`, which the file layer resolves against
the session `cd` moves (gitea #2199).

**System-level pins**: `shell_ls_lists_directory`/`shell_ls_no_such_directory`
(`tests/system/run_tests.py`) assert the SHAPE against a small, checked-in
fixture directory (`tests/system/fixtures/ls_fixture`), the `date`/`uptime`
precedent's reasoning applied to a filesystem-dependent command instead of a
time-dependent one; `dir_root_escape_refused` is the CLI end-to-end escape
pin, `file_root_escape_refused`'s sibling for readdir instead of `open()`.

### `cd` and `pwd` — a session cwd, and the link-time collision found building it

**Superseded by gitea #2199:** the state below is no longer a string of
`pathlang.c`'s. `cwd_set` moves the current os session's cwd
(`velo/session.h`, the record `os.chdir` replaces, `docs/os-api-design.md`
7.1), so a program the shell starts, a redirect and a relative `open` follow
`cd`, and each subshell runs under a session of its own; `cwd_get()` is
always `"."`; under `--file-root` the clamp at the root
is `velo_session_chdir_flags`'s `VELO_SESSION_CHDIR_CLAMP`; unrooted, `cd ..`
reaches the real parent. The rest of this section is the 80-4 record.

Backlog #80 slice 80-4, the file-root ladder's LAST slice (`docs/file-root.md`
carries the full design and DEC-80-6). **A shell-session affordance, never a
core concept**: `cd`/`pwd` hold a single PROCESS-GLOBAL string in
`src/velo/lang/pathlang.c` (never thread-local — the shell's dispatcher task
can migrate OS threads across a yield between command lines, the same reason
`velo_file_root`'s own state is a process global) and **never call
`chdir(2)`** — a velo PROGRAM's own `open()`/`dir_request()` calls are
unaffected by a shell's `cd`, exactly as DEC-80-6(a) rules. Three more `path`
natives carry it to the language surface: `cwd_get()` (the raw resolvable
text — what a bare `ls` now passes to `dir_request` instead of a literal
`"."`), `cwd_set(target)` (`cd`'s whole implementation), and `cwd_display()`
(`pwd`'s presentation). `modules/cd/cd.velo` and `modules/pwd/pwd.velo` are
each a few lines: `cd` calls `cwd_set` and turns its IoError into a
`cd: <path>: <reason>` line; `pwd` prints `cwd_display()`.

**All the security logic lives in ONE C function, `cwd_set_bytes`**, by
design — a join-then-validate split across velo and C would be a wider
surface for a security-sensitive slice to get subtly wrong. It does two
things in order: (1) a pure LEXICAL join of the argument against the current
cwd that pops a path component per `..` but never lets the stack go
negative, so **any number of leading `..`s at the root is silently
absorbed** (`cd ..` at the root stays at the root — no error, since DEC-80-6
gives no meaning to a root's own parent) rather than being handed to the
security check at all; (2) the ORDINARY `--file-root` check,
`velo_file_stat_rooted` — the same one `path.exists`/`is_file`/`is_dir`
already use (`docs/file-root.md`'s 80-1 S1 section) — on whatever candidate
step (1) produced. Because that check answers an out-of-root path exactly as
an absent one (80-1's S1 property, reused rather than re-derived here), an
actual escape attempt (`cd ../real-dir-just-outside-root`) can never be told
apart from an ordinary typo — the security property itself, not a missing
diagnostic. An absolute argument is refused outright before either step,
mirroring DEC-80-4's "no rebasing, ever" for `open()`.

**Unrooted, `cd`/`pwd` still track state without ever chdir(2)-ing.** The
same cwd string, unrooted, is what `ls`'s bare form already passed as `"."`
before this slice, so a relative `cd` there resolves against the real
process cwd exactly as an unrooted `dir_request` always has; an absolute
argument is accepted verbatim (an ordinary OS path, since there is no
sandbox to refuse it). `pwd` presents the SAME internal string two
different ways depending on whether a root is active: chroot-style (`"/"`
for the root, `"/sub"` for a subdirectory) when rooted, or the real OS
absolute path (`realpath`/`_fullpath` on the logical string) otherwise —
DEC-80-6's "no cwd notion, so the honest answer is the process's own" rule,
applied to display rather than to resolution.

**THE LINK-TIME COLLISION, found by building rather than by census.** The
design record predicted `ls` importing `path` would need no special
handling because it was the sole consumer; `cd`/`pwd` importing `path` too
(for `cwd_set`/`cwd_display`) broke that the moment all three units landed
in `velo_apps` together — `ld` reported `path`'s own helper functions
(`with_suffix`, `joined`, `Path`'s dunders, and the rest) **defined twice**.
The cause is the SAME one "Several module units in one binary" above
already names for a module's own top-level tasks (every unit's user symbols
default to the SAME `velo_user_` prefix, so `ld` cannot tell two identical
copies of `path`'s merged-in declarations apart), just triggered for the
first time by a STDLIB import rather than by two modules independently
writing a same-named helper — the loader merges an imported module's
declarations WHOLLY, not only the names a program actually uses, so any
non-native-only stdlib import costs the WHOLE module's C surface in every
unit that pulls it in. The fix is the prefix attribute already documented
above, applied for the first time in anger: `cd.velo` carries
`@abi[prefix="cdcmd"]` and `pwd.velo` carries `@abi[prefix="pwdcmd"]`, each
distinct from the other and from `ls.velo`'s own default — `ls.velo` needed
no change, since it was (and remains) the only DEFAULT-prefix consumer of
`path`. `debug` is in the same class since its accessors gained velo
wrappers that answer enums: `ps`, `uptime` and `ping` carry `pscmd`,
`uptimecmd` and `pingcmd`, leaving `dbg` the default-prefix consumer.

**Pins**: `tests/unit/test_pathlang_cwd.c` is the C-layer suite (the
`test_pathlang_dir.c` precedent: a language-level parity case cannot catch a
divergence here, since both backends reach the same C) — the default cwd,
join/clamp behaviour including the root's-parent absorption, the three
refusal codes, the two-symbol `cwd_get`/`cwd_display` agreement, and the
escape-reads-as-missing property, planted and confirmed in a scratch copy by
replacing the rooted stat call with the plain (unrooted) one: the dedicated
escape test flips from refusing (`-2`) to ACCEPTING (`0`) the exact target it
exists to refuse — the dangerous direction, not merely "something breaks".
`tests/system/run_tests.py`'s `shell_pwd_shows_root_then_subdir` /
`shell_cd_into_subdir_then_ls_lists_it` / `shell_cd_dotdot_at_root_stays_root`
/ `shell_cd_absolute_refused` / `shell_cd_escape_refused` /
`shell_cd_non_directory_refused` / `shell_cd_pwd_ls_loop` are the CLI
end-to-end pins, reusing `ls_fixture` as the `--file-root` and a new sibling
directory, `tests/system/fixtures/cwd_outside_marker/` (a REAL directory one
level above that root, checked in for the escape row exactly as
`dir_root_escape.velo`'s own fixture is). Every pattern in these rows
tolerates an optional leading `velo> ` — measured live, a command
immediately following a SILENT one (an accepted `cd`) can have its own
prompt glued to its output with no separating newline, deterministic on
multi-command sequences rather than the ~3-5% single-command flake
`shell_echo`'s own comment describes; the content itself is never corrupted
either way.

**A review Blocker, unrooted-only — the sandbox itself held.** The first pass
of `cwd_join_clamped` dropped an absolute `base`'s leading root marker (the
empty component before its first `/` read as an ordinary stray slash and was
discarded), so the NEXT relative `cd` after an absolute one silently turned
an absolute cwd into a relative one — `cd` could then "succeed" into an
unrelated directory that happened to exist under the real process cwd, with
`pwd` reporting the wrong place and no error. Unrooted only: a rooted `cd`
refuses an absolute argument outright, so the session cwd is never absolute
while a root is active, and the review's own rooted escape/symlink/
multi-step probes all stayed clean. Fixed by capturing and re-seeding the
root marker explicitly rather than letting it fall out of the ordinary
segment walk; full mechanism and the two new pins
(`test_absolute_base_then_relative_cd_stays_absolute` /
`test_absolute_base_then_dotdot_stays_absolute`) are in
`docs/file-root.md`'s "80-4 — adversarial review resolution" section.

#### Where the generated C comes from: the two-stage build

Everywhere else, `velo --emit-module` runs at build time
(`cmake/VeloModule.cmake`). The modules `velo` itself links (the shell and its
command modules, `VELO_APPS_VELO_MODULES` in `src/CMakeLists.txt`) cannot be
emitted by `velo`, so the build first links `velo_stage1`, the whole compiler
without them, and emits them with it into the build directory
(`build/src/modules/<dir>/<name>.gen.c`); nothing is checked in. The design,
the cross and MSVC builds, incremental behaviour and how to add a module are
`docs/two-stage-build.md`.

**`dbg` IS THE FIRST OF THESE WITH TWO DISPATCHERS.** It arrived (D2 slice 1)
with no row in `velo_apps_builtins[]` at all: its only consumer was
`src/velo/apps/debug_repl.c`, the `velo --debug` driver, which registers the
manifest on first use exactly as the thunks do and hands it one typed line per
invocation. That is the same "the command is a line handler" shape the three
above have — the DISPATCHER was simply the debug controller's poll hook instead
of the shell. **D2 slice 6 added the shell row**, and the velo source did not
change by a byte (`modules/dbg/dbg.gen.c` was not regenerated), which is the
whole argument for having shipped the CLI arm first
(`docs/debugger-repl.md`, DEC-D2-TOPOLOGY).

**Its row is NOT a `run_velo_command` thunk, and that is the interesting part.**
Every other velo-written command mints a task, drives it to completion on the
calling thread and is done. `dbg` cannot: its debuggee is a whole program on its
OWN OS thread, and the debug session it asks about may be touched only from that
thread's controller poll hook. So `cmd_dbg` posts the line into a one-slot
handshake (`src/velo/apps/debug_shell.c`) and spins on the reply; the poll hook
is what calls `velo_apps_module_command_run("dbg", "main", …)`, on the debuggee's
thread, with the thread's print stream pointed at the buffer the reply is drained
from. The bridge and the module are untouched — what is new is only WHERE the
dispatch happens. It is POSIX-only, where the shell server itself is.

Emission is **byte-deterministic** (measured 2026-08-29: identical md5
across repeated runs, cwds and path spellings; `emit_deterministic` keeps it
so), which is why stage 1 and a native `velo` emit the same units and the
cross build's host stage 1 emits what a Windows box would.

**A `--emit-lib` unit is TWO outputs, and the gate knows the difference by a
sibling header (gitea #350 S6).** The shape #351 brings — a velo-written
compiler pass that `velo` itself links — is the same bootstrap cycle as
`echo`, so it is checked in the same way, but `--emit-lib` writes a generated
HEADER beside the unit (the `@export` surface a host compiles against), and a
stale header is the worse drift. Such a unit is checked in as the pair
`<x>.gen.c` + `<x>.gen.h` beside `<x>.velo`, emitted FROM ITS OWN DIRECTORY
with bare basenames: `cd <dir> && velo --emit-lib --emit-lib-header
<x>.gen.h <x>.velo > <x>.gen.c`. The spelling is load-bearing (review
finding): a library unit's `velo__sites[]` fault-position table embeds the
source argument verbatim — a module unit has no such table, which is why
fifteen checked-in module units never showed it — so a unit emitted with an
absolute path is one clone's artefact and stale in every other, and one
emitted as `modules/x/x.velo` disagrees with the gate, which ctest hands an
absolute `${CMAKE_SOURCE_DIR}/modules`. The basename from the unit's own
directory is the one spelling every clone and every cwd agree on, and the
gate re-emits exactly that way (it absolutises the `velo` path and its temp
root first, since the emit runs inside a `cd`). The gate reads the unit's
KIND off the directory: a `.gen.c` with a `.gen.h` sibling is a library unit,
re-emitted with `--emit-lib` into a temp directory under the same basename
(the unit `#include`s the header by basename, so the re-emitted unit is
byte-identical) and BOTH files are diffed, each reported on its own with one
pasteable `cd … &&` fix line per unit; one without a sibling is a module
unit, re-emitted with `--emit-module` exactly as before. `--fix` rewrites
whichever half drifted. Misreading the kind cannot pass silently in either
direction — `--emit-lib` refuses a `main` and `--emit-module` requires one, so
a module beside a stray header, or a library whose header was deleted, is a
failed emit (exit 1 with velo's diagnostic); a `.gen.h` with no `.gen.c` twin
is exit 2, as a `.gen.c` with no `.velo` is. The header is `<x>.gen.h` and
not the emitter's default `<x>.h` on purpose: a checked-in header is
generated text exactly as the unit is, and what keeps a formatter off such
text is `.clang-format-ignore` — clang-format honours it, and
`tools/verify.sh`'s format-in-place rung and the pre-commit hook's format
check act through clang-format on every modified `.c`/`.h` — whose globs
key on the `.gen` infix (`modules/*/*.gen.c`, and `modules/*/*.gen.h` since
this arm; measured: `clang-format --dry-run` on a `modules/x/x.gen.h`
reported violations before the glob and none after). A plain `<x>.h`
matches no glob and would be reformatted by the first ladder that touched
it, then fail this gate on the same run. When #351 checks the first such
pair in under `src/velo/lang/passes/` (where "How this unblocks #351" puts
it), these ride with it: its directory joins the gate's ctest `COMMAND`
(the scan is per directory handed in); a glob for the pair joins
`.clang-format-ignore` (the two globs above cover `modules/` only); the
full `tidy` target's source filter (its regex covers all of `src/`) and the
two diff-scoped tidy pathspec excludes — `tools/verify.sh`'s and
`.githooks/pre-commit`'s `':!modules/*/*.gen.c'`, kept identical, the twin
rule — learn the pair, or the unit is tidy-gated on classes that are normal
for emitted C; and its own emit command uses the `cd`-and-basenames
spelling above. **#351 paid all of that** when it checked in
`src/velo/lang/passes/opaque_census.gen.{c,h}` (docs/lang/passes.md): the
gate's `COMMAND` names `src/velo/lang/passes` (alone, since the two-stage
build took the module units out of the tree), the ignore
file and both diff-tidy pathspecs list the pair, and the tidy target
excludes `src/**/*.gen.c` by regex — so the real gate now exercises the
arm's fresh path every ladder (`fresh: 16 / 16`). Before it,
`check_gen_fresh_tooling`'s cases 7–13 were the arm's only pin, and they
remain the pin of its refusals: a fresh pair
reads 2 / 2 through an absolute AND a relative directory (the fake `velo`
echoes its source argument into the unit, so any spelling but the basename
reads stale), a stale header ALONE fails and names the header, a stale unit
alone names the unit, the fix line is the `cd` form printed once, `--fix`
rewrites both or just the one that drifted, and an orphan header is exit 2
— proven to have teeth against a copy that skips only the header diff
(exactly the header cases fail, the stale-header tree reading `2 / 2`).

**It SCANS `modules/` rather than taking a list, and slice 2 is the proof that
matters.** `version` added a second checked-in unit with no edit to the ctest
command and no edit to `tools/check_gen_fresh.sh`; the gate's own line went
from `generated units fresh: 1 / 1` to `2 / 2` on the first run after the file
existed, `ps` took it to `3 / 3` on the same terms, and `dbg` to `4 / 4`. A hand-kept list would
have left the new unit compiled into the binary
and unchecked while looking exactly like coverage — the hole
`tools/check_cases_registered.sh` exists to close, avoided here by inverting
discovery. (The module units have since left the tree for the two-stage
build; the case is `passes_generated_fresh` now and scans the compiler
passes only.)

One caveat, stated in the script's header rather than assumed away: the
determinism was measured on a small program. If a feature-heavy source ever
emits non-deterministically, **this gate is the detector** — it fails on an
untouched tree. The fix is the emitter, or moving that unit back to a build-time
emit; never a looser comparison.

## Binding a C LIBRARY that velo cannot reach directly: the SHIM pattern

`sqlite3` and `pq` bind their library's own symbols, because every argument
they pass is already a velo `@extern` boundary type — a scalar, a `str`, an
opaque handle. Some libraries are not like that, and `tls` (gitea #126) is the
worked example: OpenSSL's `SSL_set_fd` wants the file descriptor behind a velo
`Socket`, and `SSL_read` wants a buffer the callee WRITES. Neither could cross
the boundary when the classifier round probed it, so a direct binding was not
merely awkward — it was impossible.

The answer is a **velo-side C shim**: a small header + `.c` of velo's own,
exporting `velo_<thing>_*` HOST symbols that the module binds by `@extern` with
NO `lib=`, as `tls` binds `velo_tls_*`. The shim owns the awkward parts — the fd, the
buffer, the library's handle triple — and hands velo only shapes that already
cross. Five properties make it work, and each is a place a second attempt could
go wrong:

1. **It lives where the layering table says its DEPENDENCIES do, not where its
   caller does.** `velo/tls.h` + `src/velo/lib/tls.c` are in `velo_lib`, beside
   `csprng.c` and `regex.c`, because the shim depends on nothing above core: it
   takes an `int` fd and returns opaque handles, and knows nothing of the AST,
   the VM or codegen. `velo_lang_rt` PUBLIC-links `velo_lib`, so the `@extern`
   rows and every emitted program reach it unchanged — and a non-language
   consumer could too.
2. **The header names no library.** One backend arm per `.c`; a second
   implementation (SChannel, mbedTLS — gitea #129) is a second file behind the
   same header, never an `#ifdef` inside the first. A build without the library
   compiles a **not-supported arm** of the same file — `velo/core/ipc.c`'s
   Windows shape — so a caller never writes `#if`; it calls `available()`.
3. **CMake detects gracefully and gates the tests.** `find_package`/
   `find_library` with a STATUS message on a miss, never a hard failure
   (`VELO_EXTERN`/libffi's idiom): a `VELO_HAVE_<X>` cache variable feeds the
   unit-test glob and the system runner's `--have-<x>` flag, so the rows that
   need the real thing skip rather than fail on a box without it.
4. **`velo --link-libs` needs a RUNTIME ROW.** A host-symbol `@extern` carries
   no `lib=`, so the alias walk prints nothing for it — but the shim's
   implementation calls the system library, and every emitted program links the
   archive the shim is in. Without a row the emitted C compiles perfectly and
   dies at the link on an undefined `SSL_new`, with no tool able to say why
   (DEC-T6-5(a) describes the identical failure for CBLAS). The row is
   PROGRAM-DERIVED — `src/velo/main.c` asks whether this program binds anything
   from the shim's `header=` — so a program with no TLS in it gets no row.
5. **The symbols must SURVIVE THE LINK.** Nothing in velo references them
   statically, so the archive member is dropped and the VM's `dlopen(NULL)`
   resolves none of them. `LINKER:--undefined=<sym>` per symbol, beside
   `velo_os_random_u64`'s and `velo_os_argv`'s, is what keeps them.

What the shim must NOT do is own what velo owns: `velo_tls_conn_free` releases
the TLS session and leaves the fd alone, because the descriptor belongs to the
`Socket` whose pool minted it. A shim that closed it would double-close at the
pool's teardown.

**And the fd's MODE is borrowed exactly as the fd is** — a lesson worth one
sentence here because it is invisible until something else breaks. The TLS shim
sets `O_NONBLOCK` at `*_begin` because no step of its own may block a scheduler
thread; it therefore SAVES the descriptor's flags and restores them at
`conn_free`. Without that, the owner's next blocking `sock_write` that fills the
send buffer fails with a spurious `IoError` — every velo `sock_*` builtin does
one blocking read/write with no EAGAIN handling — on a Socket the program never
asked to be non-blocking. Any shim that changes state on a borrowed handle owes
the same restore.

**A SIXTH PROPERTY, added by C16 (gitea #127): an operation that must WAIT is not
an `@extern` row at all — it is a `@native` BUILTIN.** An `@extern` call is
synchronous, so a handshake or a read that waits for the peer would block the
whole scheduler thread, which is the one thing a shim cannot be allowed to cost.
The `tls` module therefore has TWO layers over one shim: `@extern` rows spelling
the shim's resumable steps one-for-one (a caller drives them and decides how to
wait), and `@native` rows for the operations that park — bound to velo's own
builtin registry (`native.c`, the `bits` precedent), with a dedicated VM opcode
and a dedicated C-backend emitter arm. The dividing line is exactly "does this
wait", and the practical consequences for the next shim are worth knowing before
choosing a side:

- A `@native` row needs **a velo-side header of its own**, beside `bitlang.h` /
  `pathlang.h` / `velolang.h` — `velo/lang/tlslang.h` here — because the shim
  header is written for C (`int` fd in) while the row's C is written for velo (a
  `velo_lang_socket *` in). That header is also where any decision BOTH backends
  make has to live: the TLS one is `velo_tlslang_step_events`, which turns a
  WANT_* into a `velo_io_wait` mask, and it is the ONE copy of that rule.
- A row that PARKS is **bespoke on both backends by necessity**, not by choice:
  the VM cannot suspend inside `VELO_OP_CALL_NATIVE` (a native `fn` returns a
  value, not an outcome) and the C backend has no plain symbol to call (a task
  that parks is a state machine). The registry row carries a `park` column so
  that WHICH calls park is still named in one place; a name test in each backend
  would be the gate/emitter drift shape.
- **A parking row's handle should be an ORDINARY OPERAND**, so the park re-steps
  it on resume and nothing is held in per-task state. That is what makes a task
  cancelled mid-park harmless without any pool or lifetime machinery
  (DEC-C16-3 in `docs/classifier-app-design.md`).
- A shim's velo-facing fd accessor (`velo_tls_conn_fd`) belongs on the SHIM, is
  read only inside C, and is **never** velo surface. C15 shipped a velo-level
  `sock_fd(s)` and C16 retired it for that reason.

## License terms for third-party modules

A module may have any license, closed-source included. The Velo Tool Exception
(`LICENSES/Velo-Tool-exception.txt`) allows a module to be loaded into or linked
into `velo` when it interacts with the tool only through the **Module API**:
`velo/module.h` and the other headers under the runtime license (the `runtime`
rows of `tools/check_spdx.areas`, which is also everything a generated module
includes). Those headers never reach the compiler's internals.

A module that includes a tool header (`velo/shell.h`, `velo/apps/*`, the front
end, the VM's own headers) is not covered: it is a work based on the tool, under
the GPL. C that `--emit-module` generates from your source is yours, and it
carries the SPDX line of that source. The in-tree modules are under the tool
license; `modules/hello` and `modules/vhello` are 0BSD, so a new module can start
from either one.

## Not yet

Runtime unload + the usage-refcount needed to safely unload in-use code (plugins
are process-lifetime today); module-owned long-lived background tasks;
capability gating (#18); and inter-module `deps`/`provides` resolution.

**A velo-written `ps` — SHIPPED (D0 slice 1).** Slice 2 was scoped to port
`version` and `ps`. `version` shipped then; `ps` waited, because it is the first
command whose C body was NOT expressible as "the same statements in velo", and
the three obstacles the census named are each now closed by a piece of the
debugger core rather than by something shaped for `ps`:

- **Its task rows are not a registry read.** `cmd_ps` used to walk
  `g_velo_task_registry` from the shell thread; that was a use-after-free — a task
  can complete and be freed between the slot load and the field read — and it
  was replaced by the report request/reply protocol, where each scheduler
  copies its OWN live tasks into a caller-owned `velo_task_report_t` array at
  its own slice boundary. A native cannot return an array of structs, so
  reaching that from velo means a LATCHED record buffer plus an index accessor
  per column. **CLOSED by `include/velo/debug.h`** (the `velo_debug_tasks_*`
  cursor, a consumer-side wrapper that leaves every arm of the protocol intact)
  and the `debug` stdlib module over it.
- **`num_schedulers` is not engine state.** It is a parameter the shell hands
  each command (a C row's `run`), and there is no global to read it
  from — the integration tests pass `1` against clusters with more live
  schedulers, so a native that counted live scheduler slots would answer a
  different question and change the output. **CLOSED by
  `include/velo/lang/command_ctx.h`**, a per-thread install/restore slot in the
  shape EMB4 established for the print stream. It is installed by
  `velo_apps_builtin_run` and the module stage rather than inside
  `velo_apps_module_command_run`, because that bridge has callers with no shell
  and therefore no `num_schedulers` to pass.
- **`proc` shares its policy constants.** `VELO_SHELL_REPORT_CAP`,
  `_TIMEOUT_MS` and `_UNANSWERED_SHOWN` were named for the shell, not for `ps`,
  because `cmd_proc` reads two of them — so porting `ps` alone would have split
  three numbers across two languages. **CLOSED by moving them to ONE home**,
  `include/velo/debug.h` as `VELO_DEBUG_REPORT_CAP` / `_TIMEOUT_MS` /
  `_UNANSWERED_SHOWN`: C reads the macros, velo reads them through
  `debug.tasks_capacity()`, `debug.tasks_timeout_ms()` and
  `debug.unanswered_shown()` — the same bridge `velo.version()` is, and for the
  same reason (a velo program cannot read a C macro).

That was a task-enumeration SURFACE, and it is the same one the debugger core
(D0) needs; designing it once for both consumers is what waiting bought, and
shaping it around one command's columns is what waiting avoided. See
`docs/debugger-core.md` and `docs/ai-language-design.md`.

**THE DEFINITION OF DONE WAS BYTES.** `modules/ps/ps.velo` reproduces the
retired body's output exactly — column widths, trailing spaces, the
"... and N more" and "no answer from scheduler" lines. The tests that predated
the port grep for `SID` and an `<id> J` row, which a body with the wrong widths
would pass unchanged, so `tests/integration/test_shell_ps_velo.c` builds the
expectation from the C body's own format strings against a controlled task set
and compares the whole stream. The velo body pads with two loops
(`rjust`/`ljust`) because velo has no formatted-width printing; that is the
whole of what the C format strings contributed.

**`proc` KEEPS ITS C BODY**, and is the natural next port: it reads the same
constants (which is why they moved) and the same report protocol through the
same cursor, but it also reads two scheduler fields the enumeration surface
does not carry (`quantum_ticks` and whether the global sync pair is wired). A
port needs those as accessors first; nothing else about it is new.

For velo-sourced modules specifically: **typed factory arguments** (the string and tokenized-list arms are both
shipped — see "The entry's arguments" above; scalars parsed from words need a
parsing design of their own, and the `argv_tasks` half of the manifest is
waiting to carry them);
and a **`@module` decorator carrying the
command's metadata** (name, alias, usage, summary) so a ported builtin's table
row could be generated rather than hand-kept in C beside the `.velo` that holds
its behaviour — the one piece of `echo` that did not move. (The command whose
output reaches the dispatcher's `out`, and the argument line that reaches its
`main`, were this list's fourth and fifth items and are shipped.)

## An OOMing command ends the COMMAND, not the session (H3)

The sharp edge this section used to record — an emitted program's UNLATCHED
allocation failure calls `velo_cgalloc_die` (`velo/lang/cgobj.h`), which
reports on stderr and `_Exit`s the process, so in the forked shell **server**
one command's OOM ended every session on that server — is **closed**, and it
needed neither the completion channel this file's "Not yet" list predicted nor
any new mechanism.

**It was reachable, and for exactly the shape a shell command usually is.** An
emitted task binds the thread's error latch at entry (`emit_err_bind`): its own
`velo__status` when the program contains a fallible operation, and **NULL when
it does not**. A command that concatenates strings and prints them — `echo`, in
other words — contains no fallible operation, so it bound NULL while allocating
on every line, and `velo_cgalloc` had nowhere to report to. Measured through
the real client/server pair under an address-space cap: the server wrote
`velo: runtime error` and exited 1, taking the session with it.

**The fix is one condition in the emitter.** An arena-using `--emit-module`
unit is emitted FALLIBLE whether or not its source faults. Nothing else had to
move, because the fallible lowering is TOTAL rather than per-operation: with a
latch bound, every statement is emitted under `if (*velo__err == VELO_SUCCESS)`
and followed by a fault edge, so a latched OOM skips the rest of the body and
reaches `terminate:`. The task ends, `velo_task_drive` returns, and the session
serves the next command. The cost is one `velo_error_code_t` in the task struct
plus the guards, paid only by units that are DISPATCHED rather than run as a
process — `--emit-c` keeps the die arm, which is the right answer for a
standalone program (the alternative there is a NULL the next statement
dereferences, or a zero result printed with exit 0).

The OOM then reaches the caller like every other fault, through the task's
result slot.

**Two consequences worth knowing before reading generated C.** A module unit is
no longer byte-comparable with the same program's `--emit-c` output — measured
on `modules/echo/echo.velo`, whose source has no fallible operation: `--emit-c`
stamps `VELO_CG_MAIN_FALLIBLE 0` and emits no statement guards, while
`--emit-module` stamps 1 and guards every statement. (A program that is
fallible in its own right differs the other way too: the program unit emits a
fault-site table with external linkage and the module unit a `static` one —
see H2 in `docs/ai-language-design.md`.) And echo's emitted unit reports
`VELO_CG_MAIN_FALLIBLE 1`; the freshness gate it was checked in under at
the time is what made that visible. Pinned by
`tests/integration/test_shell_command_oom.c`, whose fixture
(`emit_module/voom.velo`) allocates without bound under a 256 MiB
`RLIMIT_AS` — the cap that makes `malloc` RETURN NULL, which a cgroup
`MemoryMax` does not.

**Several module units in one binary, and what still has to be distinct.** Any
number of generated module units link together, whether or not they are
fallible — that is what the per-mode fault-table linkage bought. What was left
was a NAME collision, not a linkage one: a module's entry task is `static
velo_user_main___I___run`, but every other top-level task it declares is external, so
two modules each writing `task helper(...)` both defined `velo_user_helper` and
`ld` refused. **`@abi[prefix="myns"]` lifts that** — write it above the module's
docstring and every C symbol the unit mints carries `myns_` instead of
`velo_user_`:

```velo
@abi[prefix="myns"]
"""A module whose emitted symbols live in their own C namespace."""
```

so the rule is now *any number of module units whose programs share no
top-level task name, **or carry distinct prefixes***. Three things the prefix
deliberately does NOT move, because a host links against them by name: the
manifest symbol `velo_module_<stem>`, the `<stem>_<task>` `@export` wrappers and
their `<stem>_init` / `<stem>_fini` boot pair (all three are the FILE STEM's
axis, already per-unit), and the runtime's own `velo_*` namespace — which is why
a prefix beginning `velo` is a compile error. The default is unchanged, so an
existing unit's symbols do not move and `modules/echo/echo.gen.c` needs no
regeneration. The value's full rule set, and why the attribute is spelled
`@abi`, are R13 in `docs/lang/naming.md`; the pin that two colliding units link
and both dispatch is `tools/emit_link_gate.sh` (ctest
`emit_units_link_together`).

## A command line is at most 255 bytes, and a longer one is REFUSED

One cap, `VELO_APPS_SHELL_LINE_MAX` in `include/velo/apps/shell_host.h`, applied
by the two readers a line comes through: the REPL's stdin
(`velo_apps_shell_read_line`) and a `.velosh` script's (`vsh.velo`). Over the
cap, both write `velo: line too long (limit 255 bytes)` and run nothing of the
line: the REPL drains its tail rather than run it as a line of its own.

Refused rather than widened because widening one buffer only moves the
disagreement: the cap has to be a single number every path can state, and a
command line is not a data channel. Pinned in `tests/integration/test_shell.c`
(the REPL, its exact bytes, and the 255/256 boundary in both directions) and
the system row `over_long_refused` (a script, on both backends).
