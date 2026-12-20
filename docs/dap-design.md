<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# D3 — the DAP server: census and design round

## Current state (2026-10-10): IN PROGRESS - D3-S1..S5 landed; S6 (IDE pass) status unverified

Status: design of record; ALL DEC-D3-* RULED AS RECOMMENDED (user, 2026-09-06).
Ladder of section 7: S1 json module, S2 core verbs, S3 driver skeleton, S4
breakpoints + execution control, S5 inspection + output, S6 IDE integration.
This doc has no per-slice SHIPPED markers except two UPDATE notes near the top
(the two UPDATE notes in section 1); the landed list below comes from git log.

Landed (git log):
- Design round, DEC-D3-* ruled:                                  2b56bd01
- D3-S1 json stdlib module (flat node table):                    d746d6dc
- D3-S2 interrupt (DAP pause) + breakpoint enumeration/clear:    157d2ff4
- D3-S3 `--dap` driver skeleton + protocol bring-up:             3f99eaf0
- D3-S4 breakpoints + execution control:                         6f5875a2
- D3-S5 stackTrace/scopes/variables/evaluate + output:           d41bb4f2
- JSON v2 real recursive DOM, DAP migrated (gitea #69 JL-S2):    8cd34453
- json lowering epic closer (gitea #69 JL-S5):                   1c7c7df8
- Module-level-name residual closed (gitea #204):                c847ac75

Not landed / unverified:
- D3-S6 (`.vscode` launch.json recipe, real-editor smoke checklist, first
  live VS Code findings): no commit found in git log; status unverified. It
  needs a real editor session.
- The doc's section 6/7 text still describes the flat JsonDoc from S1; the
  two UPDATE notes record that the recursive DOM superseded it.

Open DEC / residue:
- All DEC-D3-* ruled: JSON, SERIALIZE, TRANSPORT, TOPOLOGY, EVENTS, LAUNCH,
  REQUESTS, PAUSE, BREAKPOINTS, THREADS, EVALUATE, WINDOWS (fence: POSIX
  only), NAMES (R18/R19 written to drafts, naming.md entries status
  unverified).
- Abandon posture inherits DEC-D0-ABANDON (ruled 2026-09-03; see
  debugger-core.md); `disconnect` uses D2 S6's quit posture.
- Gitea #358 residue (debugger-core.md section 10) affects DAP setBreakpoints
  when two parkable functions share a line.

**Next slice reads:** for S6: "### D3-S6", "## 3. Census C" (3.2 launch vs
attach), "## 6.3 The launch sequencing", "## 6.5 The scope fence". For new
requests: "## 4. Census D - the request->core map", "### DEC-D3-REQUESTS",
"### DEC-D3-EVALUATE", "## 6.4 What the mapping slices actually write".
For protocol/driver changes: "## 6.2 The message discipline", "## 2. Census B
- transport", "### DEC-D3-TOPOLOGY".


*Status: DESIGN ROUND (2026-09-06). **ALL DEC-D3-\* RULED AS RECOMMENDED
(user, 2026-09-06)** — every §9 recommendation is accepted as ruled; the
R18/R19 entries are written to their DEC-D3-NAMES drafts. The slice ladder
in §7 is authorized, D3-S1 (the `json` module) first. D0
(`docs/debugger-core.md`) and D2 (`docs/debugger-repl.md`) are both COMPLETE
and are the ground this stands on; gitea #50's D3 entry
(`docs/ai-language-design.md`, the D-track) is the brief.*

**What D3 is.** The debugger core's SECOND consumer: a Debug Adapter
Protocol server, written in velo, so that VS Code (and every other DAP
client) can drive the same fifty `debug` rows the D2 REPL drives. The
argument for building it is the argument the D-track already made — this
project generalizes when a second consumer appears, and DAP is what tells
us which parts of D0/D2 were REPL-specific. The argument for writing it in
velo is the same page's: a DAP server needs JSON, string handling, sum
types over protocol messages and a long-lived driver, and every rough edge
it hits is one a user would have hit later.

**What DAP is, mechanically** (grounded here so the census has something
to check against): JSON messages over a byte stream — stdio between the
IDE and a spawned adapter process, or a TCP socket — each framed as
`Content-Length: <N>\r\n\r\n` followed by exactly N bytes of JSON. Three
message kinds, discriminated by a top-level `type` field: **requests**
(client→server: `seq`, `command`, `arguments`), **responses**
(server→client: `request_seq`, `success`, `command`, `body` or `message`),
and **events** (server→client, unsolicited: `event`, `body`). Every
message carries its sender's own monotonically increasing `seq`. The core
flow an IDE drives: `initialize` → (launch/attach) → `initialized` event →
`setBreakpoints` → `configurationDone` → run → `stopped` event → `threads`
→ `stackTrace` → `scopes` → `variables` → `continue`/`next`/`stepIn`/
`stepOut`/`pause` → … → `terminated`/`exited` events → `disconnect`.

---

## 0. The four facts that order everything else

The census produced four hard constraints. As with D2's three, they
eliminate most of the design space before any preference is expressed.
Each is measured or cited, not assumed.

1. **The existing C JSON parser cannot serve DAP, for parsing or anything
   else.** `velo/formats/json.h` exports exactly one function — the task
   `run_fn` `velo_json_parser_run` (`include/velo/formats/json.h:187`) —
   and the task is a streaming *validator/counter*: its only outputs are
   `verified_keys_count` / `verified_values_count` and a 64-byte
   diagnostics token preview (`json.h:153-170`). It builds no DOM, has no
   callback surface, and extracts no values. It also rejects any document
   whose root is not an object (`src/velo/lib/json.c:166-179`). And there
   is **no JSON serializer anywhere in the tree** (grep over
   `json_write|serialize|emit_json|to_json|encode`: zero JSON hits). So
   "bind the existing parser" is not a candidate that loses on style — it
   is a candidate that does not exist. Whatever the JSON layer is, it is
   new work in both directions.

2. **Neither transport half is speakable from velo today — so the
   transport lives in C.** The socket builtins exist and park
   cooperatively (`connect`/`listen` sync natives at
   `src/velo/lang/native.c:1631-1743`; `accept`/`sock_recv` as parking
   opcodes, `vm.c:3564-3616`, with native emitters at
   `codegen_async.c:3833-3912`), **but they are message-framed, not byte
   streams**: every send/recv crosses `velo_ipc_send_frame`/`_recv_frame`,
   which prepends/requires velo's own 4-byte LE length prefix — even over
   TCP — capped at `VELO_IPC_FRAME_MAX` 8192 (`include/velo/ipc.h:31`,
   enforced at `native.c:1765-1767`). A standard DAP client's
   `Content-Length` framing can be neither produced nor consumed through
   them. Stdio is no better: `readline(stdin())` parks per line and keeps
   the `\r` (`src/velo/lang/file.c:312-326`) so the *headers* are
   readable, but there is **no read-exactly-N-bytes primitive** (`read` is
   read-to-EOF, `typecheck.c:10327-10347`), so the JSON *body* cannot be
   framed; `print` cannot suppress its newline (`file=` is the only
   keyword, `typecheck.c:10275-10297`), there is no `stdout()` builtin for
   a write-mode wrap of fd 1, and emitted native code drives file reads
   *blocking* (`include/velo/lang/cgfile.h:54`). None of this blocks D3 —
   it decides where the framing lives (C, in the driver), and it corrects
   the D-track's own premise that "velo has one of the two halves"
   (`docs/ai-language-design.md`, D3 entry): for DAP purposes it has
   neither, and needs neither.

3. **The natural recursive JSON DOM runs on the VM and DECLINES on the C
   backend — and a checked-in velo module must lower natively.** MEASURED
   (probe, method in §10): `struct JArr: items: List[Json]` with
   `type Json = … | JArr | JObj` type-checks, runs, and renders correctly
   under the VM, and `--emit-c --why-not-native` answers
   `decline: items@20: a non-native field type (codegen.c:7171)` /
   `decline: JArr@19: struct does not lower natively (codegen.c:11836)` —
   a container-of-sum-type field is not a native shape today. Since the
   DAP handler must ship as a checked-in generated unit (the
   `modules/<name>/<name>.gen.c` pattern — velo_apps links into velo, the
   cycle `src/CMakeLists.txt:394-421` refuses), a pure-velo JSON layer
   cannot be built on the recursive sum. **The flat alternative passes
   parity today**: a node-table representation (`List[JNode]` where
   `JNode` is a struct of scalars and `str`s, parent-linked by index) plus
   a string-building serializer — with `s[i]`, `ord`, method-bearing
   builder struct and the R17 `f"\\u{o:04x}"` format spec — was probed
   through `tools/parity.sh`: `PARITY ok`, identical output both
   backends. So pure-velo JSON is viable *now*, on the flat shape, with
   zero gate work; the recursive DOM would gate D3 on an emitter epic.

   **UPDATE (2026-09-07): that emitter epic has SHIPPED** — the lowering-gaps
   ladder (LG-S1..S7, `docs/lowering-gaps-design.md`) made a container of a
   sum/protocol lower natively, and LG-S5 specifically closed this decline: a
   `struct JArr: items: List[Json]` field now emits native C (the
   `codegen.c:7171` "non-native field type" gate was the exact one it widened).
   D3 already shipped on the flat node-table shape and does not need changing;
   but a future recursive-DOM JSON v2 is now a viable native shape rather than
   a blocked one.

   **UPDATE (2026-09-11, gitea #69 JL-S2): the recursive DOM has SHIPPED and
   `json`/`dap` have been MIGRATED off the flat table.** LG-S5 (above) closed
   a container-of-sum field in general, but `Json` is SELF-recursive — a
   `List[Json]` field reachable from a member of that same `Json` sum — which
   crashed the C backend outright (`docs/json-lowering-design.md`'s probe p1:
   `--emit-c` SIGSEGV) rather than merely declining, because the pre-LG-S5
   boundary-copyability walk had no cycle guard on a sum/protocol edge.
   JL-S1 added that guard (a named decline, no crash); JL-S3 flipped the
   guard to admit the crossing with a map-threaded deep copy (so a shared or
   cyclic `Json` value keeps its sharing across a `spawn`/`await`, exactly
   like a struct graph already did). JL-S2 then rewrote `src/velo/lang/
   stdlib/json.velo` as `type Json = JNull | JBool | JNum | JStr | JArr |
   JObj` (`JArr.items: List[Json]`, `JObj.entries: List[JEntry]`) and
   migrated `modules/dap/dap.velo`'s 28 `JsonDoc`/`doc.`/`json.` sites onto
   it (`dap.gen.c` regenerated) — the flat `JsonDoc`/`JNode` table named
   throughout this fact is now GONE, not merely superseded. Two residual
   gaps JL-S2 found and closed ALONG THE WAY, distinct from LG-S5/JL-S1/
   JL-S3's own scope: (i) a fallible task's return type `T ! E` did not
   admit a bare sum/protocol `T` (`parse(text: str) -> Json ! JsonError`
   is exactly this shape) — `ctype_of_type`'s `VELO_LT_ERRUNION` arm now
   does, for the same-task synchronous `!` case only (never a spawn/await
   crossing, which stays gated by JL-S3's own admission); (ii) a sum
   declared in a NON-main module never had its VARIANT idents' `mod_id`
   stamped during `merge_program` (loader.c dispatched STRUCT_DECL/
   PROTOCOL_DECL/ENUM_DECL children but not SUM_DECL's), so a plain task
   returning a bare sum type declined to lower the moment the sum crossed
   a MODULE IMPORT boundary — invisible for every existing sum (main-module
   or same-file), and exactly the shape `import json`'s `obj_get`/`arr_at`
   need. See `docs/json-lowering-design.md` for the full design round.

4. **Two DAP requests land on genuine core gaps.** (a) There is **no
   pause verb**: the fifty D2 rows are `repl_continue`/`repl_quit`/
   `repl_step_*` and friends — grep of `vmdebug.h` and `stdlib/debug.velo`
   finds "pause(d)" only describing a task already stopped at a
   breakpoint/step; no `velo_lang_debug_pause`/`_interrupt` exists.
   Asynchronously stopping a *running* task is DAP's `pause` request and a
   primary IDE gesture. (b) **Breakpoint mutation is refused while
   stopped**: `break_clear_all` returns false changing nothing while a
   task is stopped (`vmdebug.h:304`, the S2 swallowed-stop finding), the
   clear is all-or-nothing across every source, and there are **no
   breakpoint enumeration rows** (`break_set`/`break_clear_all`/
   `break_count` is the whole surface) — while DAP's `setBreakpoints` is a
   per-source REPLACE that clients send at any time, stopped included.
   Both gaps get a DEC (§9.8, §9.9) rather than a silent workaround.

---

## 1. Census A — the JSON prerequisite

### 1.1 What exists, in detail

- The parser is a mailbox-fed multi-stack coroutine task in `velo_lib`
  (`src/CMakeLists.txt:67-81`; stacks at `json.c:125-128`) that CAN be
  pumped synchronously with no engine — `tests/unit/test_json_parser.c`
  hand-builds the mailbox and loops the `run_fn` — but per fact 1 it
  answers only "is this valid JSON and how many keys/values did it have".
  Feeding it from a `@native` row is *possible* and buys nothing.
- The layering is a non-issue either way: `velo_lang` already PUBLIC-links
  `velo_lib` (`src/CMakeLists.txt:161` — the lexer drives velo_lib's regex
  scanner, `src/velo/lang/lexer.c:24`), so binding `json.h` would add no
  new edge. This removes the one structural argument that might have
  favoured reuse.
- The stdlib precedent for each candidate mechanism exists: host-symbol
  `@extern` binding a velo_lib facility (`stdlib/regex.velo:32` →
  `velo_regex_*`), `@native` rows over a purpose-built lang-side C core
  (`stdlib/debug.velo`'s 64 rows → `debuglang.c`; `path.velo`'s 16 →
  `pathlang.c`), and **pure velo** (`argparse.velo`, 436 lines, states in
  its own header that nothing in it is `@extern`/`@native`; `sort.velo`).
  A new stdlib module is a file drop: `cmake/embed_velo.cmake` globs the
  directory (`src/CMakeLists.txt:98-99`), the loader resolves the name
  against the embedded table before touching the filesystem
  (`loader.c:165`, `:185-191`). No C list to edit.

### 1.2 What DAP actually needs from JSON

Parse: navigate a request — `type`/`command`/`seq` at the top,
`arguments` one level down, `arguments.source.path` and
`arguments.breakpoints[i].line` at most three deep; values are str, int,
bool, and small arrays/objects of the same. Serialize: build responses and
events of the same shapes, with correct string escaping (`"`, `\\`,
control characters as `\u00XX`) and exact bytes (the driver counts them
into `Content-Length`). Floats occur in principle (JSON numbers) and
barely in practice (DAP traffic is ints); `int("42")`/`float("3.5")` both
exist as builtins (probed, both backends). Performance is irrelevant: DAP
messages are small and human-paced.

What DAP does *not* need: streaming (a message is complete before it is
parsed — the driver's framing guarantees it), documents beyond a few KB
except pathological `setBreakpoints`, or float round-tripping fidelity.

### 1.3 The three-and-a-half candidates

- **(a) Bind the existing C parser.** Dead on the census — fact 1. To
  serve DAP it would need value extraction added in C *and* a serializer
  written from scratch, i.e. it collapses into (b) with extra steps.
- **(b) A new C core + `json` stdlib `@native` rows** — parse into a
  latched C-side document, accessor rows to walk it, builder rows to
  serialize (exactly `debuglang.c`'s idiom). Works on both backends by
  construction, no gate exposure. Cost: the D-track's "written in velo"
  point is conceded for the one layer that is most naturally *language*
  work, and every future velo user of JSON gets a C-flavoured cursor
  API instead of values.
- **(c) A pure-velo `json` stdlib module on the FLAT representation** —
  parse into a `JsonDoc` holding `List[JNode]` (kind / key / str-value /
  int-value / float-value / parent-index columns), query helpers over it
  (`obj_get`, `arr_len`, `arr_at`, `as_int`, `as_str`, …), and a
  string-building writer with escaping. MEASURED viable natively today
  (fact 3's parity probe). Cost: a parser in a language with no byte
  type — `str` is the byte carrier (`len` is bytes, `s[i]` a 1-char str,
  `ord` exists), which the probe shows is workable; and O(n²) string
  concatenation in the writer, irrelevant at DAP sizes.
- **(c′) Pure velo on the recursive sum DOM.** The best *language* answer
  and the one fact 3 blocks: it gates D3 on widening the native gate to
  container-of-sum struct fields. That widening is real emitter work on
  the axis the struct_is_native-elimination epic is still finishing, and
  making it a D3 prerequisite couples two epics. Recorded as the natural
  follow-up that would let `json` v2 expose a value-shaped API, not as
  the v1 path.

Recommendation is (c) — DEC-D3-JSON, §9.1.

---

## 2. Census B — transport

### 2.1 The facts

All in fact 2, with these additions:

- **Log lines must not touch stdout.** The log stream is settable
  (`velo_log_set_destination`, `src/velo/utils/log.c:41-53`; NULL stream
  drops output, `log.c:64-66`) and the engine's init/shutdown INFO lines
  go to stderr under the current CLI defaults (measured). A DAP driver
  must *force* the destination off stdout regardless of CLI/env, since a
  single stray line corrupts the protocol stream.
- **The debuggee's own `print` must not touch stdout either.** Under
  `velo --debug` the program prints straight to the terminal — correct
  for a REPL, fatal for DAP. The per-thread print stream seam
  (`include/velo/lang/print_stream.h:79`, the S6 capture pattern in
  `src/velo/apps/debug_shell.c`) is the built answer: install an
  `open_memstream` capture, drain it at each driver touch, and turn the
  bytes into DAP `output` events.
- **TCP for a C driver is cheap but unnecessary for v1**: VS Code spawns
  a launched adapter over stdio by default; `--dap-port` would be one
  `cli_options.spec` row later (`cli_options.spec:14-31` — a row needs no
  consumer edits) plus a plain C `listen`/`accept` in the driver.
- **Raw-byte socket builtins for velo** (a `sock_send_raw`, or a stream
  mode) would be new language surface with its own naming round, and the
  8 KiB frame cap and 4-byte prefix are load-bearing for the shell
  protocol — not something to bend for one consumer.

### 2.2 The consequence

The transport and framing belong to the C driver in every viable v1
design, which converts the "stdio vs socket" question from a language
question into a driver flag — and stdio-only is the smallest honest v1.
DEC-D3-TRANSPORT, §9.3.

---

## 3. Census C — hosting, launch and attach

### 3.1 What the D2 topology already settles

- **`velo_lang_vm_run` owns its thread** — creates its own scheduler and
  engine and blocks until the program ends (D2 fact 1,
  `docs/debugger-repl.md` §0). A debuggee is "whatever thread called
  `velo_lang_vm_run`".
- **The only safe place to touch the session is the debuggee's own
  thread**, through the controller's `arm`/`poll` hooks — the session is
  unsynchronised process-global state (`vmdebug.h:203-205`,
  `docs/debugger-core.md:894-897`). The fifty `debug` rows touch it
  directly; calling them from any other thread is a data race. This
  single fact kills "the DAP server is a standalone parking velo program
  that drives the debugger": even with raw sockets, its row calls would
  race the debuggee.
- **Two drivers of `modules/dbg/dbg.velo` already exist** and are the
  pattern library: `src/velo/apps/debug_repl.c` (465 lines — the
  `velo --debug` arm: attach at `src/velo/main.c:988`, pre-run prompt in
  the *arm* hook, per-stop prompt in the *poll* hook, poll-with-timeout
  per DEC-D2-PROMPT (a)) and `src/velo/apps/debug_shell.c` (1094 lines —
  the S6 shell arm: debuggee on a second OS thread, every operation
  marshalled through a report-protocol-shaped one-slot handshake, replies
  deferred across a resume). D3's driver is the THIRD member of this
  family, and — pleasantly — the CLI shape needs none of S6's threading:
  a `velo --dap` process is `velo --debug` with a framed reader where
  `fgets` was.
- **A velo command handler is a per-invocation task with no cap that
  matters**: `velo_apps_module_command_run` mints the task and drives it
  to completion on the calling thread with no engine (D2 fact 2); the
  args line crosses by a `strlen`-sized copy into the task's own
  allocation (`modules/echo/echo.gen.c:92-106`) — so a whole DAP message
  can be the args, unbounded (the 255-byte cap is the *shell line*
  transport, not this seam; the 8 KiB cap is the *shell frame*, also not
  this seam). One boundary: args is a C string, and JSON text never
  contains a raw NUL (it must be escaped as `\u0000`), so nothing is lost.
- **A faulting handler is contained but silent**: a module task is
  emitted fallible (H3, `codegen.c:21769-21800`) but latches its fault
  and reports SUCCESS-with-truncated-output
  (`module_command.h:97-102`). The driver must treat a FAILURE drive —
  and, more importantly, a reply that is not one complete JSON line — as
  "answer this request with a C-built error response", not as protocol
  bytes.

### 3.2 Launch vs attach

**Launch** maps exactly onto what exists: the DAP `launch` request
carries the program path; the driver loads and compiles it (errors become
a failed launch response — the compile diagnostics are already
synchronous on this thread, the S6 deviation-5 lesson), arms the session,
services `setBreakpoints`/`configurationDone` from the *arm* hook (the
pre-run phase, where D2 sets its pre-run breakpoints), then enters
`velo_lang_vm_run`, servicing everything else from the *poll* hook.

**Attach** has nothing to attach to: the session is in-process
(DEC-D0-ATTACH (a)), there is no cross-process debug channel, no
inject-into-a-running-`velo` mechanism, and D0 fenced "any wire protocol"
out of the core. An attach story would be a fourth topology (a debug
socket in every `velo` process) — its own epic, not a D3 slice.
DEC-D3-LAUNCH, §9.6.

---

## 4. Census D — the request→core map

The 3-verbs-1-noun table (`docs/debugger-core.md` §6) predicted this
census; here is the full v1 map with what each request finds. "Row"
means an existing `@native` row in `stdlib/debug.velo` (64 total: the 14
D0 introspection rows and the 50 D2 debugger rows, C cores in
`src/velo/lang/debuglang.c`).

| DAP request | maps onto | status |
|---|---|---|
| `initialize` | static capabilities | trivial (handler constant) |
| `launch` | the driver (a C verb, exactly as S6's `dbg run` is C) | exists as pattern |
| `setBreakpoints` | `break_set` per line; replace-set needs clear | **GAP** — fact 4(b): no per-source or per-site clear, no enumeration rows, `break_clear_all` refuses while stopped. DEC-D3-BREAKPOINTS |
| `configurationDone` | end of the arm-hook phase | exists as pattern (D2's pre-run prompt exit) |
| `threads` | `tasks_request(debuggee_scheduler())` + the cursor rows | exists (S1+S5). No name column (DEC-D0-ENUM's held fence) — names are synthesized `task <id> (<type>)` |
| `stackTrace` | `stop_nframes` + `frame_name`/`frame_path`/`frame_line`/`frame_col` | exists (S3 — pulled forward from D3 by DEC-D2-FRAMES, as designed) |
| `scopes` | one static "Locals" scope per frame | trivial |
| `variables` | `set_frame` + `frame_locals` + the `local_*` columns (name/defined/kind/int/float/bool/str bytes) | exists (D0 S4 + D2 S1/S3). Scalars and strs only; a struct local renders as its type name, an Array as a summary — no child expansion in v1 |
| `continue` | `repl_continue` | exists |
| `next` / `stepIn` / `stepOut` | `repl_step_over` / `repl_step_into` / `repl_step_out` | exists (S2) |
| `pause` | — | **GAP** — fact 4(a): no core verb stops a *running* task. DEC-D3-PAUSE |
| `evaluate` | the `print` mechanism (name→slot scan over `locals`, derivable in velo) + `array_*` stats for tensor names | exists for names; expressions were excluded by D0 and stay excluded. DEC-D3-EVALUATE |
| `disconnect` | S6's `quit` posture: `repl_quit`, refuse/resume rules per DEC-D2-ABANDON-POLICY | exists; inherits the OPEN DEFECT posture (below) |

| DAP event | source | status |
|---|---|---|
| `initialized` | driver, after launch's compile succeeds | pattern exists |
| `stopped` | the poll hook's new-stop detection (S1 deviation 10's auto-`where`, S6's queued announcement — same trigger, new rendering) with `stop_reason` (breakpoint/step) | exists |
| `continued` | optional; emit on serviced resume | trivial |
| `output` | the drained per-thread print-stream capture (§2.1) | pattern exists (S6's drain) |
| `terminated` / `exited` | run end — the driver's `debuggee_alive` arm; exit code from the run result | exists |

Unsupported-in-v1 (answered with `success:false` or a false capability):
`attach`, `restart` (VS Code relaunches the adapter process instead —
which works naturally, one debuggee per process), `terminate` (DAP's
graceful-kill; `disconnect` covers v1), conditional/function/data
breakpoints, `setVariable`, `stepBack`, `source`, `loadedSources`,
`runInTerminal`. Gradient watchpoints stay with the tape (T7 per the
D-track); time-travel stays declined (DEC-50-SCOPE).

**The abandon posture carries over unchanged.** DEC-D0-ABANDON is RULED
(2026-09-03: resume or kill, never abandon); a `disconnect` while a *spawned* task is
stopped takes S6's route — resume, wait, say so on stderr — rather than
inventing a third posture.

---

## 5. Census E — naming territory

- **`json` and `dap` are unclaimed**: no stdlib module, no naming.md
  entry, no neighbor uses either (grep clean; `docs/backlog.md:41` names
  "http/json/html modules" as vision only, and backlog items 20/21 use
  "serialize/deserialize" for future *task snapshotting* — a vocabulary
  neighbor to avoid colliding with, not a claim). R9 (modules: lowercase
  single words, `docs/lang/naming.md`) fits both.
- **The naming freeze applies in full**: a new stdlib module's surface —
  type names (`JsonDoc`, `JNode`, a writer), verb names (`parse`,
  `dumps`?), error name (`JsonError`) — needs its R-entry BEFORE
  shipping (R12's rule). Python's `json.loads`/`dumps` is the R3
  candidate to argue against explicitly: `loads` returns dynamic nested
  values in Python, and velo's flat-table `parse` returns a document
  handle — borrowed names with changed semantics are what R3 exists to
  prevent, so a velo-shaped surface with the Python names *rejected for
  cause* is the honest entry (the R17 pattern: borrow letter-for-letter
  only where semantics match).
- **The `dap` module needs an `@abi` prefix from birth**: it will import
  `json` (bodied pure-velo tasks merge into `dap.gen.c` wholly —
  `docs/modules.md:813-832`), and any second checked-in unit that ever
  imports `json` collides at link under the default prefix. The
  `cd`/`pwd` precedent (`modules/cd/cd.velo:58`) and R13's value rules
  apply.
- **`--dap` (and a later `--dap-port`)** are `cli_options.spec` rows; CLI
  flags are outside the language surface but the R-entry should note them
  for the record, as DEC-D2 rounds did for `--debug`.

DEC-D3-NAMES, §9.13.

---

## 6. The design

**One sentence: `velo --dap` is `velo --debug` with a framed reader where
the prompt was — a third driver over the unchanged fifty rows — and
everything between the frame boundary and the row calls is velo.**

### 6.1 The pieces

- **`src/velo/apps/debug_dap.c`** — the driver, `debug_repl.c`'s sibling.
  Owns: the `Content-Length` framing (read headers, read exactly N bytes;
  write `Content-Length`, body, `fflush`), forcing the log stream off
  stdout, the print-stream capture and its drain, the launch sequencing
  (§6.3), the per-message dispatch of the velo handler, the seq counter,
  the stop/run-end detection that triggers event dispatches, C-built
  error responses for a handler that faults, and shutdown. It reuses the
  arm/poll hook attach surface `debug_repl.c` uses, single process,
  single thread — none of S6's handshake machinery is needed.
- **`modules/dap/dap.velo` (+ checked-in `dap.gen.c`)** — the protocol
  brain, a per-message handler in the `dbg.velo` mold: `task main(args:
  str) -> int` receives one envelope (§6.2), parses the JSON with the
  `json` module, dispatches on `command` (a `match` over the request
  set), calls the same `debug` rows `dbg.velo` calls, and prints the
  reply message(s). Stateless between invocations, like every module
  command — all session state stays in C, read back through rows, which
  is D2's own rule and needs nothing new.
- **`src/velo/lang/stdlib/json.velo`** — the pure-velo JSON module
  (DEC-D3-JSON): `parse(text) -> JsonDoc ! JsonError` into the flat node
  table, query helpers, and the escaping string writer. A stdlib module,
  not a `dap` internal, because JSON is the general-purpose half of this
  work — the backlog's own vision list names it.

### 6.2 The message discipline

- **The handler emits one JSON message per output line.** The velo writer
  produces single-line JSON (every `\n` inside a string is escaped by
  construction), so the driver frames each captured line as one DAP
  message. This is the whole splitting contract, and it is checkable: a
  captured line that does not parse as a JSON object is a handler bug the
  driver answers with an error response, never forwards.
- **The driver passes an envelope, not bare JSON.** The handler needs the
  server-side `seq` (a stateless handler cannot number its own messages)
  and, on event dispatches, the drained program output. The envelope is a
  small header line ahead of the body — base seq, a kind tag
  (request / stop / run-end), and the drained output length + bytes —
  with its exact spelling owned by the slice. The handler answers
  requests with a response (and any events it owes), and answers a stop
  dispatch with `output` event(s) + the `stopped` event.
- **All protocol JSON has one author: the velo handler.** The driver
  writes bytes it captured, plus exactly one C-built shape — the error
  response for a handler that faulted or produced a non-message — whose
  strings are all driver-owned constants (no user data to escape).
  DEC-D3-EVENTS, §9.5.

### 6.3 The launch sequencing

```
velo --dap
  ├─ log stream → stderr; stdout reserved for protocol
  ├─ C read loop (blocking; no engine yet):
  │    initialize        → dispatch handler → capabilities response
  │    launch            → load + compile (fail ⇒ error response, exit)
  │                        → initialized event → launch held open
  ├─ arm hook (pre-run, the D2 pre-run-prompt slot):
  │    setBreakpoints    → dispatch handler → break_set / verified flags
  │    configurationDone → response; then complete the launch response
  └─ velo_lang_vm_run(program)          — blocks, program runs
       └─ poll hook (every controller dispatch):
            poll(stdin, ~20 ms) for a frame → dispatch handler
            new stop?   → drain output → stop dispatch → stopped event
            run ended?  → drain → terminated + exited events
```

The pre-run/post-run split is exactly D2's (`arm` for before, `poll` for
during — the S1 measured finding), and the poll cadence question is
DEC-D2-PROMPT re-answered the same way for the same reason (§4.2 of
`docs/debugger-repl.md` promises the program keeps running while no
client traffic pends; a blocking read would freeze the engine between
messages, which for an IDE-driven server is most of the time).

### 6.4 What the mapping slices actually write (the sharp bits)

- **`setBreakpoints`** implements DAP's per-source replace against
  whatever DEC-D3-BREAKPOINTS rules: with the recommended core widening,
  the handler enumerates existing breakpoints (new rows), clears, and
  re-sets the union of "other sources' kept set + this source's new
  list", answering each with `verified` from `break_set`'s return.
- **`threads`** reports every task the cursor reports, but v1 control is
  single-target (the S5 model: a breakpoint stops only the target):
  control requests naming a non-target thread answer `success:false`,
  and the `stopped` event names the target's id. DEC-D3-THREADS.
- **`variables`** uses `variablesReference = frame index + 1` (0 is
  DAP's "not expandable"), decodes it back through `set_frame`, and
  renders each local from its `local_kind` + scalar/str columns. An
  `Array` local's value string is its shape/dtype plus the S4 statistics
  — the tensor-debugging dogfood, for free, in the IDE's variables pane.
- **`evaluate`** is the `print` mechanism: scan `frame_locals` for the
  name, render as `variables` does (arrays included). Anything that is
  not a plain in-scope name answers `success:false` with "expressions
  are not supported yet". DEC-D3-EVALUATE.

### 6.5 The scope fence, stated

POSIX-only (DEC-D3-WINDOWS — the transport choice keeps the eventual
port small: no `velo_ipc` dependency; the port's bill is the stdin poll
and an `open_memstream` shim). Launch-only (§3.2). VM debuggee only
(D0's own fence). One client, one debuggee, one controllable target. No
expression evaluation, no conditional breakpoints, no variable child
expansion, no `setVariable`. Every fence answers cleanly on the wire —
a false capability or a `success:false` — never a hang or a silent drop.

---

## 7. The slice ladder

Each slice independently pinnable; the json module first because
everything else consumes it. Model sizing per the queue cadence (Sonnet
default, Opus where the slice touches the patching machinery or
first-of-kind driver structure).

### D3-S1 — the `json` stdlib module *(Sonnet, once the surface is ruled)*
`stdlib/json.velo`: `parse` → flat `JsonDoc`, the query helpers, the
escaping writer, `JsonError` with position. Pure velo, no C, no gate
work (fact 3's probe is the feasibility proof). Pins: `lang_cases` rows
over parse/query/serialize round-trips (malformed inputs, escapes,
`\uXXXX` both directions, nesting, big ints), codegen-parity cases (the
suite runs them on both backends), and the `api_documented` gate covers
the docstrings. Teeth: standard.

### D3-S2 — the two core verbs DAP is missing *(Opus)*
(a) `interrupt` (the DAP `pause`): stop a *running* target at its next
statement — the step machinery's patch-all with no depth filter, armed
from a running state, new stop reason `pause`; must respect the
swallowed-stop rules S2/S3 established (sites stay patched until
detach). (b) The breakpoint surface DAP's replace-set needs:
enumeration rows (`break_count` exists; add per-index line/path
accessors) and clear-while-stopped minus the stopped task's own site
(the S2 hazard is the *active* site — the widening must re-argue that
boundary, which is why this is Opus). Both are `debug` rows + C core +
unit/`lang_cases` pins; `dbg.velo` may adopt `interrupt` later but is
not touched here.

### D3-S3 — the driver skeleton + protocol bring-up *(Opus)*
`--dap` CLI row, `debug_dap.c` (framing, log/print-stream discipline,
envelope, seq, error path, launch sequencing), `modules/dap/dap.velo` v0
handling `initialize`/`launch`/`configurationDone`/`disconnect` +
`initialized`/`terminated`/`exited`, `dap.gen.c` checked in (freshness
gate auto-discovers it — inverted scan). Pin: a scripted DAP client in
`tests/system/run_tests.py` (Python speaks Content-Length framing in a
dozen lines) driving a canned sequence over a pipe; assert the response
`request_seq`/`success` fields and event order, not byte-exact JSON.

### D3-S4 — breakpoints + execution control *(Sonnet)*
`setBreakpoints` (over S2's surface), `threads`, `continue`/`next`/
`stepIn`/`stepOut`/`pause`, `stopped`/`continued` events. Pins: scripted
sequences — set/hit/step/pause/re-set-while-stopped; the pause pin runs
a long loop and interrupts it.

### D3-S5 — inspection + output *(Sonnet)*
`stackTrace`/`scopes`/`variables` (frame refs, Array summaries),
`output` events from the drain, `evaluate` (names + array stats).
Pins: scripted sequences over a fixture with frames, locals of every
kind column, an Array, and prints interleaved with stops.

### D3-S6 — the IDE integration pass *(Sonnet)*
A `.vscode` `launch.json` recipe (type `velo`, `debugAdapterExecutable`
→ `velo --dap`) documented in `docs/`, a real-editor smoke checklist,
and whatever the first live VS Code session finds — budgeted as a slice
because D2's every driver slice found one thing the design did not have.
Residue lands in the doc's §7 addenda, per house style.

**Prerequisite chain**: S1 → S3 → S4/S5 (either order) → S6; S2 is
independent of S1/S3 and must land before S4's `pause` and
re-set-while-stopped pins.

---

## 8. Naming — the R-entries this needs

- **R18 (proposed) — the `json` module surface.** Module name `json`
  (R9). Surface to rule: `parse(text: str) -> JsonDoc ! JsonError`;
  `JsonDoc`/`JNode` (CapWords per R2's container/type convention);
  query verbs (`obj_get`/`arr_at`/`arr_len`/`as_int`/`as_str`/
  `as_float`/`as_bool`/`is_null` — free functions or `JsonDoc` methods,
  to be argued in the entry against R11's method-vs-free-function
  split); the writer (`JsonWriter` with `obj`/`key`/`item`/`close`
  methods, or a `dumps`-shaped one-shot over a builder). Explicitly
  reject `loads`/`dumps` as R3 borrowings whose Python semantics
  (dynamic nested values) velo's flat handle does not honour — or adopt
  `dumps` alone if the writer's one-shot shape matches Python's closely
  enough; the entry decides.
- **R19 (proposed) — the `dap` module and driver flags.** Module name
  `dap` (R9), `@abi[prefix=...]` per R13 (needed from birth — §5),
  `--dap`/`--dap-port` recorded. New `debug` rows from D3-S2
  (`interrupt`, `break_line(i)`/`break_path_*(i)` or similar) follow the
  debug module's existing row conventions and ride this entry.

Both entries are written and ruled before their slices ship (R12's
freeze rule); the recommendations inside DEC-D3-NAMES are the drafts.

---

## 9. The DEC questions

### DEC-D3-JSON — what is the JSON layer?

**(a) Bind the existing `velo_lib` parser.** Not viable — it is a
validator/counter with no value extraction, no DOM, no serializer, and
an object-only root (fact 1). Fixing that in C is option (b) wearing a
reuse costume.

**(b) A new C core + `@native` rows** (the `debuglang.c` idiom: latched
document, accessor rows, builder rows). Both-backends-honest by
construction, no gate exposure, fastest to write. Cost: the layer most
shaped like language work is conceded to C, and velo users get a cursor
API forever.

**(c) A pure-velo stdlib module on the flat node table (recommended).**
MEASURED viable natively today — the parity probe (fact 3) exercises
every needed shape. Real dogfood on exactly the axes the D-track names
(string handling, structs, match, format specs), a reusable `json`
module for every future velo program, zero C, zero core risk. Cost: a
handle-plus-queries API rather than nested values (the honest cost of
fact 3), and toy-grade throughput that DAP never notices.

**(c′) Pure velo on the recursive sum DOM.** Blocked by the measured
native decline (`codegen.c:7171`); adopting it makes a codegen widening
a D3 prerequisite. Recorded as the natural `json` v2 once
container-of-sum fields lower — the flat parser's node table is an
implementation detail a value-shaped API could later wrap, so (c) does
not paint over this door.

*Recommendation: (c).* If the maintainer would rather not put a parser
in the stdlib in velo, (b) is the fallback; (a) is not on the table.

### DEC-D3-SERIALIZE — how are responses/events built?

**(a) A string-building writer in the same velo `json` module
(recommended).** Escaping probed on both backends (including
`f"\\u{o:04x}"` via R17). One module owns both directions; the handler
builds messages the way it reads them.

**(b) C builder rows.** Only coherent under DEC-D3-JSON (b).

**(c) Hand-built f-strings in `dap.velo`, no writer.** Rejected:
escaping written once per call site is the bug factory the writer
exists to prevent.

*Recommendation: (a) — really a corollary of DEC-D3-JSON (c), listed
because the brief asks it separately.*

### DEC-D3-TRANSPORT — stdio, TCP, or both?

**(a) stdio-only v1 (recommended).** VS Code's default for a launched
adapter; the C driver reads fd 0 / writes fd 1; smallest surface;
nothing about it precludes TCP later.

**(b) stdio + `--dap-port` TCP in v1.** One spec row + C
`listen`/`accept`; defensible, but it adds a second accept/lifecycle
path to the first protocol bring-up for a client mode VS Code does not
need for launch.

**(c) velo-side transport.** Blocked today on both halves (fact 2) and
undesirable even later: the framed shell surface's 4-byte prefix and
8 KiB cap are load-bearing elsewhere, and raw-byte builtins would be a
separate naming/design round.

*Recommendation: (a), with (b) as a later one-slice addition if a
remote-attach IDE story ever wants it.*

### DEC-D3-TOPOLOGY — where does the DAP server run?

**(a) `velo --dap`: a third driver in the `debug_repl.c` family
(recommended).** Single process, single thread — the T-A shape with a
framed reader replacing the prompt. C owns transport/framing/lifecycle;
`modules/dap/dap.velo` owns every protocol byte, dispatched per message
from the arm/poll hooks like `dbg.velo` is per line. Nothing of S6's
handshake or second thread is needed. All fifty rows and `dbg.velo`
unchanged.

**(b) A standalone velo server program.** Triple-blocked: no raw-byte
transport from velo (fact 2), the `debug` rows are unsynchronised
off the debuggee's thread (§3.1), and a velo program cannot host a
second program in its engine (D2 fact 1) nor own an OS thread.
Would need marshalled row variants + hosting machinery — an epic, for
no consumer benefit over (a).

**(c) DAP through the shell server.** Wrong shape — IDEs spawn adapters
directly; the shell's one-connection untyped-frame channel adds nothing.

*Recommendation: (a).*

### DEC-D3-EVENTS — who authors protocol JSON?

**(a) The velo handler authors everything; the driver only frames
(recommended).** The driver dispatches the handler for stops and
run-end with an envelope carrying the drained program output; the
handler emits `output`/`stopped`/`terminated`/`exited` like any other
message. One JSON author, one escaping implementation. The driver's
only C-built shape is the fixed-string error response for a faulted
handler (H3's silence, §3.1, makes this arm mandatory in some form).

**(b) C builds the fixed-shape events, velo builds responses.** Fewer
dispatches, but C grows an escaping implementation (paths and program
output are user data) — the exact duplication (a) exists to avoid.

*Recommendation: (a).*

### DEC-D3-LAUNCH — launch, attach, or both?

**(a) Launch-only v1 (recommended); the program path comes from the
`launch` request** (no positional argv — protocol-pure, and what VS
Code sends). `attach` answers `success:false`.

**(b) Launch + a same-process pseudo-attach** (e.g. `velo --dap
prog.velo` waiting for an attach). A protocol costume over launch;
adds a mode without adding a capability.

**(c) Real cross-process attach.** A fourth topology (a debug channel
in every velo process) — its own design round, out of D3.

*Recommendation: (a).*

### DEC-D3-REQUESTS — the v1 request/event set

**(a) The §4 tables (recommended)**: initialize, launch,
setBreakpoints, configurationDone, threads, stackTrace, scopes,
variables, continue, next, stepIn, stepOut, pause, evaluate,
disconnect; events initialized, stopped, continued, output,
terminated, exited; everything else a clean `success:false` or a false
capability.

**(b) Minus pause and evaluate** (if their DECs go the other way): the
set still drives a full VS Code session; the pause button errors and
the watch pane says "not supported".

*Recommendation: (a) — it is the smallest set in which a first VS Code
session feels like a debugger rather than a demo.*

### DEC-D3-PAUSE — the missing core verb

**(a) Add `interrupt` to the core in D3-S2 (recommended).** Stop a
running target at its next statement: the step machinery's patch-all
arm with no depth filter, armable while running (from the poll hook —
same thread, same safety argument as every session touch), stop reason
`pause`. Small by construction because S3 already built the patch-all
and the stay-patched rule; the new part is arming outside a stop,
which must re-walk the swallowed-stop reasoning (why it is Opus).

**(b) Fence: `pause` answers `success:false`.** Honest but visibly
lame in an IDE (the pause button is how a user grabs a spinning
program — the one case where breakpoints cannot help because none is
placed).

*Recommendation: (a).*

### DEC-D3-BREAKPOINTS — DAP's replace-set vs the core's surface

**(a) Widen the core in D3-S2 (recommended): breakpoint enumeration
rows + clear-while-stopped that refuses only the stopped task's active
site.** The S2 refusal guarded against un-patching under a stopped
task; the hazard is the site the stopped task resumes through, and the
widening must re-argue that boundary precisely (Opus work). With it,
`setBreakpoints` is a straightforward enumerate/clear/re-set in the
handler and every IDE gesture (toggling while stopped is *the* common
one) just works.

**(b) Driver-held pending set: queue mutations made while stopped,
apply at the next resume.** No core change, but the driver grows
protocol state the design otherwise keeps at zero, and the response
must claim breakpoints it has not applied (or mark them unverified and
re-announce — a `breakpoint` event — on resume: more machinery, worse
fidelity).

**(c) Fence: while stopped, `setBreakpoints` answers all-unverified.**
Wrong-feeling in exactly the most common gesture.

*Recommendation: (a), falling back to (b) if the boundary re-argument
in S2 finds the widening unsafe.*

### DEC-D3-THREADS — tasks as threads, and who is controllable

**(a) Report every task the cursor reports; control only the target
(recommended).** `threads` is the S1/S5 cursor verbatim; names
synthesized from id + type char (the no-name fence of DEC-D0-ENUM
stands); control requests for a non-target thread answer
`success:false` with "v1 debugs one task — use the REPL's `target` model";
the `stopped` event carries the target's id. Honest about the core's
v1 scope (one stopped task; DEC-D0-SCOPE reserved the subtree pause
for v2) while keeping the thread list informative.

**(b) Report only the target.** Hides real information the cursor
already has, and makes the picker gesture (choosing a debuggee) less
discoverable later.

*Recommendation: (a).*

### DEC-D3-EVALUATE — what does `evaluate` do in v1?

**(a) In-scope variable names only, plus Array statistics
(recommended).** Exactly `print`'s mechanism (a velo-side name→slot
scan D2 already ships) rendered through the `variables` formatter;
an Array name answers its shape/dtype/stats line — the tensor-debugging
story surfacing in the IDE's watch pane. Anything else:
`success:false`, "expressions are not supported yet".

**(b) No evaluate.** Cheaper by one handler arm than (a), and loses
the watch pane entirely.

*(Real expression evaluation is not an option in this round: D0
excluded it, and nothing since has built an evaluator over a stopped
frame.)*

*Recommendation: (a).*

### DEC-D3-WINDOWS — the fence

**(a) POSIX-only v1, stated in the CLI row's help and refused loudly
(recommended).** What the eventual port needs, named now because the
transport choice shrank it: no `velo_ipc` (stdio transport), so the
bill is a Windows stdin poll for the poll hook and an `open_memstream`
shim for the capture — the same two items the S6 arm's POSIX-only note
carries. The debuggee side (`velo --debug`) already works on Windows.

**(b) Port in v1.** Buys a platform before the protocol has an IDE
session on any platform.

*Recommendation: (a).*

### DEC-D3-NAMES — the R-entries

**(a) R18 + R19 as drafted in §8 (recommended)**: `json` with a
velo-shaped surface (Python `loads`/`dumps` rejected-for-cause or
partially adopted in the entry's own argument), `dap` with an R13
prefix from birth, the S2 `debug` rows riding R19.

**(b) Defer R18 and give `dap` a private JSON helper.** Rejected:
the parser exists either way, and hiding it in `dap.velo` forfeits the
one general-purpose deliverable of the epic while still occupying the
design space a later `json` module would need.

*Recommendation: (a). The entries ship with D3-S1/S3 respectively,
ruled before their slices per the freeze.*

---

## 10. Appendix — census method

- Three read-only sweeps over the tree (JSON machinery; sockets/stdio/
  file surface; stdlib + checked-in module patterns and naming), each
  claim carried here with its file:line.
- Probes, all in the session scratchpad (no repo copy, no tree edit),
  run against the tree's own `build/src/velo` and `tools/parity.sh`:
  - `json_probe.velo` — recursive sum DOM (`type Json = … | JArr |
    JObj`, `List[Json]`/`Dict[str, Json]` fields, recursive render):
    VM runs it correctly; `--emit-c --why-not-native` declines with
    `items@20: a non-native field type (codegen.c:7171)` and
    `JArr@19: struct does not lower natively (codegen.c:11836)`.
  - `json_flat_probe.velo` — flat node table (`List[JNode]` of
    scalars/strs), method-bearing builder struct, `s[i]`/`ord`
    escaping with `f"\\u{o:04x}"`: `tools/parity.sh` reports
    `PARITY ok`, byte-identical output on both backends.
  - `numconv_probe.velo` — `int("42")` and `float("3.5")` both exist
    and answer correctly.
  - Incidentals recorded while probing: booleans are `True`/`False`
    (R1) and containers `List`/`Dict` (R2) — the checker's rename
    diagnostics fired exactly as naming.md promises; module-command
    args are copied at `strlen` size (no cap) per
    `modules/echo/echo.gen.c:92-106`; engine INFO logs land on stderr
    under current defaults (measured with `2>/dev/null`).
- Protocol facts (framing, message kinds, request/event names, the
  configuration sequence) are stated from the DAP specification as
  summarized in the preamble; the scripted-client pin in D3-S3 is
  where they get executable teeth against a real client library.
