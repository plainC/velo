<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Architecture layers

## Architecture Layers

The codebase is built in layers whose dependencies point **strictly downward**.
Each layer is its own static library (`src/CMakeLists.txt`); the
`-Werror=missing-prototypes` linkage flags are applied per target, so an
accidental upward dependency (a lower layer using a higher layer's symbol)
**fails to link** rather than silently compiling — that is the enforcement, not
convention.

```
velo_core  ◄──  velo_lib  ◄──  velo_lang_rt  ◄──  velo_lang  ◄──  velo_apps  ◄──  velo (executable)
```

| Layer (target) | Dir | Depends on | What lives here |
|---|---|---|---|
| **core** (`velo_core`) | `src/velo/core/` | — (+pthreads) | The runtime "needed by everybody": engine, scheduler, task, task_pipeline, mailbox, ref, qsbr, ipc, sync, thread, spsc_queue, future. Plus the log module (`src/velo/utils/`). |
| **lib** (`velo_lib`) | `src/velo/lib/` | core | Collections & formats that build on core but the scheduler does not need: ptrie(+gc/writer), hashmap, json, regex. |
| **language runtime** (`velo_lang_rt`) | `src/velo/lang/` | lib | The objects of the language an emitted program links; see [Runtime vs tool](#runtime-vs-tool). |
| **language tool** (`velo_lang`) | `src/velo/lang/` | runtime | The front end, the VM and the C generator. Never in an app. |
| **apps** (`velo_apps`) | `src/velo/apps/` | core, lib, lang | The shell: `modules/shell/vsh.velo` (the REPL, the command table, the POSIX sh language) and the C half of its commands (`builtins.c`; docs/shell.md). Two downward edges beyond core, both for a command's *implementation*: **lib** for `eval`'s Lisp evaluator, and **lang** for `module_command.c`, which installs the print stream (`velo/lang/print_stream.h`) a velo-written command's output crosses on — a compiled thread-local, not a header one, so installer and generated module share one slot. **The shell and its command modules are written in velo** (`VELO_APPS_VELO_MODULES` in `src/CMakeLists.txt`), and builtins.c and the debug drivers reach each by name (`velo/apps/linked_modules.h`). Their C is **emitted at build time** by `velo_stage1`, the compiler without them (the two-stage build, `docs/two-stage-build.md`); only the compiler passes stay checked in. |
| **executable** (`velo`) | `src/velo/` | all of the above | `main.c` + `cli.c`. The CLI parser is part of the executable, not a library layer — nothing else needs it. |

Key seams to respect when extending the system:

- **Commands are data.** A shell command is a row of `modules/shell/vsh.velo`'s
  `_commands` (name, alias, usage, summary, kind of body) plus its body: a
  module named in `k_stage_modules`, or a C handler in `k_c_commands`, both in
  `src/velo/apps/builtins.c`. `help` is generated from the table, and
  `test_shell_table_matches_the_c_side` holds the two halves together.
- **The engine does not parse the CLI or own logging policy.** `velo_init(void)`
  does core-only init. The executable parses the CLI (`cli.c`) and configures
  logging through the log module's string-driven seam
  (`velo_log_set_level_from_string`, `velo_log_set_destination`) before calling
  `velo_init()`. Keep `cli` out of the library layers.
- **Public headers under `include/velo/` are a flat namespace** (with
  `collections/`, `formats/`, `utils/`, `apps/` subgroups). Only *source* files
  are grouped by layer on disk; `#include "velo/<name>.h"` paths do not encode
  the layer. The private `sync.h`/`thread.h`/`internal.h` are the exception — they live in
  `src/velo/core/` and are included as `velo/core/<name>.h`.

## Runtime vs tool

This boundary is the license boundary: the runtime side is LGPL-2.1-or-later with
the Velo Runtime Library Exception, the tool side GPL-2.0-or-later with the Velo
Tool Exception (`LICENSE`), and `modules/` carries the tool license too, hello and
vhello 0BSD. `tools/check_spdx.areas` is the file table and
`spdx_headers` holds this section's lists to it.

| Side | Targets | Reaches an app as |
|---|---|---|
| **runtime** | `velo_core`, `velo_lib`, `velo_lang_rt` | link: `libvelo_lang_rt.a libvelo_lib.a libvelo_core.a`; compile: the headers below; lowering: every stdlib `.velo` |
| **tool** | `velo_lang`, `velo_apps`, `velo_modules`, `velo` | never |

`velo_modules` is a tool target because it links into the `velo` binary; a
generated module inside it still needs only the runtime, so it links
`velo_lang_rt`. `velo_add_library()` and `velo_add_module()` hand their target
the runtime alone. A host that calls the compiler (`test_lang_astexport`) names
`velo_lang` itself.

**One copy of the list per language**: `tools/runtime_archives.sh <dir>` for
shell, `VELO_RUNTIME_ARCHIVES_ARGS` (each path quoted for a compile
definition) / `_LIST` in `src/CMakeLists.txt` for CMake.
A consumer never globs `libvelo_*.a`: that names the compiler.

**The rest of an app's link line is `velo --link-libs <prog>`**, plus `-lm
-lpthread` (and `-ldl` for a CMake list). Nothing else: libffi is a VM dependency
and stays with `velo_lang`. The flag's OpenSSL row reads the emitter's own bit,
because the parking TLS natives alone leave no `@extern` in the unit.

### The measured set

`tools/runtime_census.py`: emit every program of the corpus, link it with a map,
take the union of archive members. Corpus (2026-10-31, master 091881cd): every
`# @case` of `tests/lang_cases/`, `examples/`, `apps-velo/`, the `task main`
programs of `modules/`, 7178 programs. 2339 declined or were rejected at emit
(rejection cases, mostly), 51 did not compile (mostly an `@extern` naming a
test's absent header); 4788 linked. POSIX and the MinGW cross-link gave the same union
(MinGW: 3 more programs stop at the compiler, absent POSIX headers, and they
pull nothing the others do not). A `--emit-c --trace-gen` build adds `gen_trace`. `--strict`
linked all 4789 on the documented line below, every symbol resolved.
`lexer_line`, `mangle_reserved` and `token` are the line lexer and what it
reads (the scanner rules, the keyword table, the escape and reservation
rules, the kind names): the compiler's `lexer.c` drives the same rules, and an
app that colours velo source links them (DEC-IDE-12/13 (a), relicensed to the
runtime's licence by their author).

| Archive | Linked into some app | Linked into none |
|---|---|---|
| `velo_lang_rt` | cg_engine cgdomain command_ctx debuglang fault_print file formatlang future_pool gen_trace lexer_line logginglang mangle_reserved mathlang pathlang print_stream region_pool reqchan socket subprocesslang syslang tensoraccel tlslang token trap tzlang velolang | none: this archive is exactly the measured set, and the gate holds it there |
| `velo_lib` | csprng cuda_args os_env regex subprocess tls tz | hashmap json lisp lisp_eval lisp_repl lisp_session ptrie ptrie_gc ptrie_writer |
| `velo_core` | arena chan cpu_topology debug dynlib engine extern_pool extern_tier file foreign_producer future io ipc lang_cluster launcher log mailbox memstats module nursery qsbr ref region schedstats scheduler sync task task_pipeline termination thread timer | chan_host module_loader periodic spsc_queue supervisor |

**`velo_core` and `velo_lib` stay whole.** Neither holds a compiler object, the
whole of both links with no tool archive (the gate's closure check), and a static
link pulls only the members a program reaches, so an unused one costs an app
nothing. `log`, `memstats` and `schedstats`, the candidates for a move, are in
every app. The unlinked members are general library code an embedder can call
(`supervisor`, `ptrie*`, `json`). `lisp*` is the one group that is a tool in
practice (the shell's `eval`), so its files are under the tool license although
its objects sit in `libvelo_lib.a`: no app links them and no other member of the
archive references them.

`launcher` and `subprocess` are runtime by ruling DEC-266-1 (2026-11-01): a
compiled program that imports `subprocess` must run commands, so the launcher
links into it, forks before its threads, and an app stays one file. `launcher`
reaches every app, because the cluster boot calls it, and starts nothing unless
asked. Both postdate the census above.

### Two seams the split needed

- **`debug` reaches the VM through a table.** Before the split, a program
  importing `debug` (`ps`, `uptime`) linked `vm.c` and with it the whole compiler
  (59 tool objects in `modules/ps/ps.velo`'s map) and needed libffi, OpenSSL and
  CBLAS for code it never ran, because the rows read the VM's debug session. A
  session only exists inside `velo`. The rows are runtime (`debuglang.c`) and ask
  `velo/lang/debug_session.h`'s table, which `velo_lang_debug_attach` installs;
  with no table each row answers as a detached session does, pinned by
  `test_debug_session`. The table is the pattern for any later runtime call into
  a tool: the tool installs, the runtime names nothing above it.
- **The fault renderer left `diag.c`.** Every app reports through
  `velo_lang_fault_print`; the rest of `diag.c` is compile-time diagnostics.
  `fault_print.{h,c}` is the runtime half and `diag.c` renders through it.

### What compiles into an app

**Headers**, the velo headers the corpus's compiles read (74): `arena bitops chan
chan_host config csprng cuda_args engine extern_pool file formats/regex future io
ipc launcher limits macros mailbox memstats module nursery os_env ref region
schedstats scheduler subprocess task task_pipeline timer tls types tz
utils/task_list version`, and
under `lang/`: `bitlang bytesrepr cg_engine cgarray cgchan cgdomain cgfile cgkeyed
cgobj cgrt cgsock cgstr cgstruct cgtls debuglang dtype fault_print faultmsg file
float_ops formatlang future_pool gen_depth int_ops lexer_line lexer_rules logginglang mangle_reserved mathlang pathlang print_stream
region_pool render reqchan socket subprocesslang syslang tensorkern tlslang token trap type tzlang utf8 value
velolang`, plus `gen_trace` in a `--trace-gen` build. `tools/runtime_census.py` prints the current list; the runtime's own
objects also read `array_stats.h`, `debug_session.h` and `exit_kind.h`.

**The stdlib**: every `src/velo/lang/stdlib/*.velo` a program imports is lowered
into that program's own C. The host driver an `--emit-c` program is linked with
(`tests/system/codegen_driver.c`) is on the app side too, which is why that one
file under `tests/` is 0BSD.

### The gate

`runtime_link_boundary` (`tools/runtime_link_gate.sh`): the three runtime
archives link whole-archive with only their system libraries (a runtime->tool
reference fails even with no program reaching it); a sample covering every
`velo_lang_rt` member links on them plus `--link-libs`, and no map names a tool
archive or a compiler object; every `velo_lang_rt` member is pulled by the sample,
so a compiler object moved down fails. A new runtime object adds a sample
program. MSVC follows the same targets: `velo_lang_rt` is an ordinary static
library, and `cmake/VeloHostExports.cmake`'s `.def` pulls the stdlib's host
`@extern` rows from it like any other archive.

## What the executable exports

`velo` links with `ENABLE_EXPORTS` so a plugin and a host `@extern` can reach the
runtime. On ELF every default-visibility global lands in the dynamic symbol
table, and a dlopened library's calls bind to the executable FIRST (global scope
before its own, with `RTLD_LOCAL` too, unless the library was linked
`-Bsymbolic`, the call is static or hidden, or it was opened `RTLD_DEEPBIND`). So an
exported name is a name no library
can have for itself: a library defining `unify` called the checker's and
segfaulted (gitea #907).

| Target | Visibility | Why |
|---|---|---|
| `velo_core`, `velo_lib`, `velo_lang_rt` | default | Their `velo_` names are the plugin ABI: emitted C and hand-written modules resolve any of them from the host, and a host `@extern` finds them by `dlsym`. Hiding the targets would also change what an emitted program or `--emit-lib` library links. |
| `velo/lib/lisp*.c` | hidden (per source) | The one runtime exception: linked statically by `velo_apps` and tests, reached by nothing loaded, and `lisp_` is not a reserved prefix. |
| `velo_lang`, `velo_apps`, `velo_modules`, `velo` | hidden (`C_VISIBILITY_PRESET`) | The compiler is not an ABI. |
| `velo_plugin_<name>` | default | The host `dlsym`s them (`velo_module_entry`). A plugin loads `RTLD_LOCAL`, so its names reach nothing else. |

- **`velo_` and `_` are reserved in a loaded library**: it cannot reuse a runtime
  name. Everything else, the allowlist's names apart, is its own.
- **A tool symbol a plugin must reach is spelled `VELO_HOST_EXPORT`**
  (`velo/module.h`), today the `velo_apps_shell_*` host surface, which vsh's
  `@extern`s on the VM reach. Do not add a list
  beside it.
- **A runtime global read by a public macro or inline is exported**, so it has
  a `velo` in its name (`g_velo_*`, `tl_velo_*`).
- **All 41 host `@extern` names live in `velo_lib`**, so the Windows `.def` and
  the ELF rule agree without sharing a list. A host `@extern` in a tool target
  would resolve on Windows and not on ELF, so a host `@extern` must live in a
  runtime target.
- **Windows**: PE exports nothing unasked and an image binds its own calls, so
  the clash does not exist there and the preset is not set. MSVC keeps the
  generated `.def`; MinGW keeps `--export-all-symbols`.

Gate `dynamic_exports` (`tools/check_dynamic_exports.sh`,
`tools/dynamic_exports_allow.txt`): an exported name with no `velo`/`_` prefix, or
defined by a tool archive, needs a reasoned row. Pin `parity_extern_name_clash`
and `extern_name_clash_preload` in `system_codegen_parity`.

## Further details

The layer table:

| Layer (target) | Dir | Depends on | What lives here |
|---|---|---|---|
| **core** (`velo_core`) | `src/velo/core/` | pthreads | engine, scheduler, task, task_pipeline, mailbox, ref, qsbr, ipc, sync, thread, spsc_queue, future; plus the log module (`src/velo/utils/`) |
| **lib** (`velo_lib`) | `src/velo/lib/` | core | ptrie(+gc/writer), hashmap, json, regex |
| **apps** (`velo_apps`) | `src/velo/apps/` | core, lib, lang | the shell (`modules/shell/vsh.velo`) and the C half of its commands (`k_c_commands`, `k_stage_modules` in `builtins.c`). The velo-written modules' C is emitted at build time by `velo_stage1` (`docs/two-stage-build.md`) |
| **executable** (`velo`) | `src/velo/` | all | `main.c` + `cli.c` (the CLI parser belongs to the executable) |

And the shell-command rule's wording: "the shell framework is never edited".
