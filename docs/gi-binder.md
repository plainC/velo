<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# The GObject-Introspection binder (gitea #35)

Design document for binding GObject libraries (GLib / GIO / GTK /
GStreamer) from `domain.velo` by reading `.typelib` metadata — the
PyGObject/Gjs capability, built on velo's `@extern` meta-API "extended
to cover existing gaps" (the issue's own framing). User-ranked highest
value 2026-08-21; partial shipping explicitly allowed. Slice 1 is
SHIPPED (below); this document is the design step the remaining slices
implement against.

## The central decision: compile-time typelib, not runtime dynamism

PyGObject and Gjs bind DYNAMICALLY: attribute lookup at run time walks
GI metadata and builds a call on the spot. That model is structurally
wrong for velo — the language is FULLY STATIC (no `any`, no boxing; the
load-bearing invariant), and a runtime binder would reintroduce exactly
the tagged-value dynamism the epic history removed.

The velo-shaped answer is the HYBRID:

- **Read the typelib at COMPILE TIME.** A `@gi_import`-style meta form
  (the `@` layer's whole model: compile-time evaluation synthesizing
  program pieces) reads the `.typelib` through libgirepository while the
  compiler runs, and synthesizes TYPED declarations — `@extern` tasks,
  handle structs, enums — that the one shared checker sees like any
  hand-written declaration.
- **The VM calls through libffi** frames built from the same metadata —
  the `@extern` machinery it already has.
- **The C backend emits DIRECT calls** — the GLib/GTK headers exist, so
  the emitted C `#include`s them and calls symbols directly, exactly as
  every `@extern` lowers today.

This preserves no-boxing AND gets static checking over GTK — something
PyGObject cannot offer. The cost is that a typelib is read at compile
time, so the compiling box needs the runtime `.so` and the `.typelib`
files (both ship in the runtime packages, verified below — the -dev
package is NOT needed for the VM path).

## Slice 1 — bootstrap — SHIPPED, AS BUILT

The proof that the FFI reaches GI, with ZERO language changes:
`tests/system/scripts/gi_enumerate.velo` loads GLib's typelib and
enumerates its namespace through today's `@extern` surface alone —
opaque handles for `GIRepository`/`GITypelib`/`GIBaseInfo`, the sqlite3
module's nullable-pointer idiom (a handle struct for `GError **`,
passed `None`), `str` in and out, and the new **`"girepository-1.0"` lib
alias** (fourth in the table; VERSIONED because the alias name is also the `-l`
flag `--link-libs` prints — `-lgirepository` names no library anywhere
(review Blocker) — and girepository-2.0 is a different API; runtime name
`.so.1` first, same reasoning as sqlite3's — the unversioned `.so` is a -dev symlink most
user boxes lack, this dev box included).

Facts the slice established:

- `g_irepository_get_default` / `require` / `get_n_infos` / `get_info` /
  `g_base_info_get_name` / `g_base_info_unref` all marshal through the
  existing libffi path; GLib 2.0's namespace enumerates (970 infos on
  this box's GI 1.86).
- Detection lives in the TEST RUNNER at run time (`ctypes.util.
  find_library` — ldconfig, the loader's own mechanism), not in CMake:
  `find_library` needs the -dev symlink, which a runtime-only box does
  not have. The row (`lang_extern_gi_enumerate`) skips without GI and
  asserts only VERSION-STABLE facts (namespace non-empty, first info
  named) — counts and ordering move between GI releases.
- girepository-2.0 (GLib 2.80+'s merged copy) also ships here with a
  DIFFERENT API (`gi_repository_*`); the versioned alias binds 1.0 and
  leaves `"girepository-2.0"` free as its own alias when targeted.

## The `@extern` gap census (what the remaining slices must close)

| Gap | GI reality | velo answer |
|---|---|---|
| Callbacks / signals | `g_signal_connect` takes a C function pointer + user_data | SHIPPED headless on BOTH backends (7a Emit + 7b swapped connections + emit_cast= supplying the G_CALLBACK cast): timeouts and GObject signals forward into velo channels, parity + ASan green. Open: the generator arc (per-class connect helpers), argument-carrying payloads, per-parameter casts (the GClosureNotify residue), GTK composition. |
| `GError **` | out-param, callee allocates | CLOSED (slices 6a+6b): the `@extern` handle VIEW reads message/domain/code through the pointer (GLib has no getters), and gi_bind emits the raw-`Out[GError]`-plus-fallible-wrapper pair with a per-module GIError prelude. Void throws returns and methods-with-throws stay fenced. |
| Transfer/ownership | `transfer none/container/full` annotations per param/return | STR RETURNS CLOSED for the g_free CONVENTION (T-CAP a — GI records no allocator, so a namespace with its own documented releaser is bound wrong undetectably; known limitation): `@extern` grew `free="<symbol>"` and gi_bind emits `free="g_free"` for a caller-owned utf8 return — both wrappers release after their copy (ASan-validated, 301 calls zero leaks). Remaining: transfer on ARGUMENTS, containers, and BOXED/fundamental handle returns (GI records no portable releaser; the GParamSpec class is deliberately fenced — g_object_unref is the wrong releaser for a non-GObject fundamental, review-measured to fail its assertion). |
| Refcounted handles | `g_object_ref_sink` on wrap, `g_object_unref` at last release | THE MANUAL HALF SHIPPED (slice 5): every OBJECT-kind handle gets a typed `<stem>_unref` binding over `g_object_unref` emitted beside its declaration, and transfer-full OBJECT returns now BIND — ownership follows the stdlib's manual-release convention (sqlite3.close, pq.clear; ASan-proven, 202 leak lines without the unref, 0 with). Deliberately NOT the destructor seam: an automatic last-release hook needs handle refcounting in the language (the recorded "destructor hook dissolved" history), and the manual convention is what the rest of the stdlib already teaches. Boxed/struct kinds stay fenced (GI records no per-type releaser); `g_object_ref_sink` for floating refs waits for the constructors/methods arc. |
| Arrays / GList / GSList | C arrays with length params, linked lists | The char** IN-parameter half is CLOSED (T-CAP b: `List[str]` crosses as a NULL-terminated array — g_strjoinv round-trips, composing with free= in one call), AND `tools/gi_bind.velo` now DETECTS the shape (gi_strv slice): a NOTHING-transfer, zero-terminated GI_ARRAY_TYPE_C argument of utf8 elements generates as `List[str]`, pinned on g_strjoinv/g_strv_length. TRANSFER is checked for this one argument shape (unlike every other argument kind — see the generator's KNOWN GAPS note): g_strfreev's zero-terminated utf8 argument is transfer-full (GLib's own strv destructor) and binding it unguarded is a live double-free — review-caught and fenced with a named skip reason. The LENGTH-CARRYING half is now PARTIALLY CLOSED too (T-CAP c, gitea #35): a NOTHING-transfer, NON-zero-terminated `GI_ARRAY_TYPE_C` argument of `guint8` elements whose length parameter sits immediately after it, is itself a plain IN integer, and whose function does not throw generates as `List[u8]` paired with the new `array_len="<length param name>"` `@extern` attribute — the length is auto-supplied from the list's own count and omitted from the velo signature entirely (base64_encode, uri_escape_bytes, compute_checksum_for_data all round-trip; a SECOND counted-array parameter on one declaration, e.g. compute_hmac_for_data's key+data, still declines — `array_len=` is one string per declaration). Remaining: non-`guint8` element widths (gint/gdouble siblings — not proven against a real function on this box), a non-adjacent length parameter, fixed-size arrays, GList/GSList, and array RETURNS. |
| Varargs | `g_object_new(...)` | DECLINE; GI marks them and ships `_valist`/property-array variants — bind those. |
| `bool` at the boundary | `gboolean` is `gint` | CLOSED (T-BOOL): velo `bool` at the boundary IS the int-width C boolean (gboolean's exact ABI), normalized `!= 0` on the way back — the generator now maps `gboolean` to `bool`, and a dispatched (`runtime=`) bool crosses the tier as a normalized 8-byte payload read width-agnostically. A true `_Bool` API is declared `u8`. |
| The mainloop | `g_main_loop_run` never returns | The PARK half is solved (gitea #33 / S7a): `runtime="noreturn"` runs the loop on a dedicated scheduler. NOT yet solved: THREAD AFFINITY — GTK requires every call on the loop's thread, and a later `runtime="complex"` call acquires whichever dedicated scheduler is free (a different OS thread). Talking to a live loop needs thread-pinned dispatch or `g_idle_add`, which is the callbacks row — RETIRED by slice 8's cooperative pump: a GUI task OWNS GTK on one velo thread and pumps g_main_context_iteration itself — no cross-thread GTK calls exist to marshal, and g_idle_add stays unbuilt-because-unneeded. The tier remains the headless side-loop shape (7a). |

## Slice 2 — the binder surface — DECIDED: GENERATION, not a meta form

The slice-2 design question is answered, and not with `@gi_import`:
the binder is a GENERATOR — `tools/gi_bind.velo`, a velo program (the
dogfood of slice 1's own machinery) that reads a namespace's typelib
through GI and PRINTS an ordinary `.velo` module of `@extern`
declarations, which the user checks into their project and imports
like any module. **Vala's `vapigen` is the precedent** — the one
static language that binds GObject at scale does it by generating
static bindings from GI metadata, not by compile-time dynamism.

Why generation beats a `@gi_import` meta form (the recorded reasons,
so the alternative is not re-derived):

1. **The compiler stays hermetic.** A `@gi_import` means the TYPE
   CHECKER dlopens libgirepository and makes FFI calls mid-compile —
   compilation output would silently depend on the box's installed GI
   state. A generated file is inspectable, diffable, and versioned.
2. **Zero new language surface.** No new attribute (naming freeze
   untouched), no loader changes, no exposure to the recorded DECL
   trap (feedback_new_decl_kind — synthesizing top-level declarations
   is a capability no existing meta form has, and merge_program's
   count/fill path is the recorded heap-corruption hazard).
3. **Version pinning is solved by construction**: the generated file
   IS the pin; regeneration is a deliberate, reviewable act. It is a
   PLATFORM pin too (review SF4): GI resolves `gulong`/`gsize` to
   fixed-width tags when the typelib is compiled, so the widths are
   the generating box's ABI — the generated docstring stamps the
   resolved typelib version and says "regenerate per target".
4. **Partial shipping is natural**: the tool's admission gate grows
   per slice (scalars → strings → handles → …); what it cannot yet
   express it SKIPS with a printed reason (the decline-don't-misbind
   posture, in the CG_DECLINE / `--why-not-native` convention).
5. **Both backends for free**: the generated module is ordinary
   `@extern` — the VM binds via libffi, the C backend emits direct
   calls, and every future `@extern` capability (the gap census) flows
   to GI bindings without touching the binder again.

Enum-constant discipline: the tool reads GI's type system through
`g_type_tag_to_string` / `g_info_type_to_string` and dispatches on the
STRINGS — no GITypeTag numeric constants copied from a header this box
does not even have. The few unavoidable numerics (GIDirection IN=0,
GITransfer NOTHING=0) are ABI-frozen since 2010 and documented at the
use site.

The native include-path gap is CLOSED for GLib (T-INCLUDE, then GIR5):
`velo --include-flags` is the `-isystem` sibling of `--link-libs` — a
per-alias candidate-directory table in dynlib, probed on the box
against the declaration's OWN header so a printed flag always names a
directory that actually contains it. (`-isystem`, not `-I`, since
GTK4-NATIVE: every directory it can name belongs to somebody else's
project, and the emitted C is compiled `-pedantic-errors -Werror` on
the principle that a warning there is a message about the EMITTER — a
stray `;` in GTK 4.22's own header is not one. See
`include_dir_emit` in main.c.) T-INCLUDE printed ONE dir per
alias, which is not what GLib needs: `<glib.h>` sits under a fixed
prefix while the `glibconfig.h` it includes is GENERATED into an arch
libdir (`/usr/lib/<triplet>/glib-2.0/include` on Debian multiarch,
`/usr/lib64/...` on Fedora), and either flag alone compiles nothing.

GIR5 makes that a table row rather than a pkg-config dependency. An
alias may carry COMPANION groups
(`velo_dynlib_include_companions`), each a MARKER header plus its own
ordered candidate list; once the declaration's own header is found,
each group prints the first candidate that holds its marker. The
probe is what makes listing every distro spelling safe — a wrong-arch
candidate has no `glibconfig.h` and is skipped, so the multi-dir
answer keeps the single-dir safety argument exactly. `glib-2.0` is
also now a lib ALIAS (`-lglib-2.0`, runtime soname first), which is
what earns it any flags at all: a fixture spelling
`lib="libglib-2.0.so.0"` is a PATH, and a path gets neither `-l` nor
`-I`.

Two consequences, both verified on this box: `tools/parity.sh` now
compiles and runs the GLib fixtures unaided (`emit_register.velo` and
the live mainloop `gi_emit_ticks.velo` both `PARITY ok`), and
`gi_emit_ticks` joins the runner's runtime-extern parity block behind
a `_have_glib()` guard. The `girepository-1.0` row grew glib's two
dirs as companions for the same reason (`<girepository.h>` pulls
`<glib-object.h>`) — that half is UNVERIFIED here: this box has the
GI runtime but not the `gobject-introspection` dev headers, so the
primary probe finds nothing and the companions are never reached.
Other libs' aliases grow include rows, and companion rows, as they
are bound.

## Slice plan (partial shipping is fine)

1. **Bootstrap** — SHIPPED (above).
2. **The binder surface** — SHIPPED with the decision: `tools/
   gi_bind.sh` (a thin runner adding `--quiet --quiet-result` — before
   gitea #271 the CLI printed main's return value unless told not to,
   which corrupted the generated module, measured; since #271 not
   printing is the default and `--quiet-result` is a kept no-op alias)
   over `tools/gi_bind.velo`, generating
   scalar/str-admissible plain functions (no methods, no throwers,
   IN-args only; `gboolean` → `i32` (superseded by T-BOOL: now
   `bool`); utf8
   returns only transfer-none — a transfer-full return would leak
   through the copying wrapper), a printed `# skipped:` reason per
   declined symbol, and an optional allowlist. Round-trip proven: a
   generated GLib module imports and calls through the FFI
   (`bit_storage(255) == 8`); the `gi_bind_tooling` gate runs
   generation, round trip, skip reasons and the loud missing-typelib
   fatal against the REAL typelib, skipping 77 without GI. Nominal
   handles surfaced one more idiom: `GITypeInfo`/`GIArgInfo` ARE
   `GIBaseInfo`s in C, but each needs its own unref declaration over
   the same symbol (same-symbol-many-decls is legal and the intended
   spelling).
3. **Enums + opaque handles** — SHIPPED (own review round): an
   interface-tagged type resolves through `g_type_info_get_interface` —
   enum/flags map to `i32` (GI enums are gint-backed, the `bool` census
   row's sibling posture); a POINTER to a registered object/struct
   becomes a generated opaque handle named by its GTYPE NAME
   (`@extern[name="GMainContext *"] struct GMainContext`) — GI's short
   names collide across libraries (75 names on this box claimed by 2+
   C types; GdkWindow and GtkWindow are both "Window", and a
   short-named Gtk-3.0 module did not PARSE — the review's Blocker),
   while GType names are unique in a linked program. The GType name
   equals the C type name by GObject CONVENTION, not guarantee
   (`cairo_t` registers as "CairoContext"): a convention-breaking type
   is invisible on the VM (a pointer is a pointer) and fails loudly
   under `--emit-c`; the authoritative `c:type` lives only in the GIR
   XML. An OWNED (transfer-full) true-GObject return binds with a typed
   unref (slice 5's manual-release convention); a transfer-NONE return
   is a BORROW, not safety — velo takes no reference, so holding it
   past the call's documented validity is a use-after-free the binder
   cannot detect, and slice 5 deliberately does NOT change that (the
   automatic refcount seam stays future work). Callbacks, GInterfaces, unions, by-value and
   non-registered structs skip named (a non-registered struct's GType
   name is NULL, which marshals as an empty velo str — probed, and the
   guard is pinned). Round-trip proven: `main_context_default()`
   yields a live non-None handle through a generated module; the full
   Gtk-3.0 and Gio namespaces generate modules that parse and run on
   the VM, with no unreferenced handle declarations (a skipped
   function's handles never leak into the module).
4. **Strings + transfer rules** — `transfer none` borrows (copy in),
   `transfer full` returns owned memory velo must free.
5. **GObject handles + manual release** — SHIPPED (see the census row):
   typed unrefs + transfer-full object returns; the automatic
   destructor seam stays future work by design.
6. **`GError **` → `T!E`** — SHIPPED (both halves): 6a added the
   language capability (`@extern` handle VIEWS — GLib has no getters,
   so reading message/domain/code needs field views through the
   pointer), and 6b lifted the generator's `throws` skip. A throwing
   function binds as a module-private raw `_x(..., gerr: Out[GError])`
   plus a fallible wrapper `x(...) -> T ! GIError` that reads the view,
   `g_error_free`s, and `fail`s — one GError-view/GIError/releaser
   prelude per module. The wrapper spells WIDENED types (a plain task
   cannot name `i32`). Round-tripped live on both backends
   (spawn_check_wait_status: success and failure paths; the native
   compile needed hand -I flags — see the residue below). Remaining
   fences: a VOID throws return (derives to a bare out — a different
   wrapper shape), and methods-with-throws (the instance arc). The
   `filename` tag rode in: an OS-encoded filename ARGUMENT binds as
   `str` (returns keep their skip — the free= logic keys on utf8).
   RESIDUE — CLEARED by GIR5. It read: no generated module's emitted
   C compiles through the gates, because GLib needs TWO include dirs
   (glib-2.0 + glibconfig.h's libdir home) and `--include-flags`
   printed one dir per alias. With the companion table and the
   `glib-2.0` alias in place, a module generated with
   `tools/gi_bind.sh GLib 2.0 '<glib.h>' glib-2.0` compiles and RUNS
   through `tools/parity.sh` unaided (verified: `bit_storage(255)`
   `spaced_primes_closest(20)`, `PARITY ok`). Note the fourth argument
   must be the ALIAS: a soname still binds on the VM and still earns
   no `-l` and no `-I`.
   The duplicated-prelude question is ANSWERED, and the answer is NO
   COLLISION: two generated modules, each carrying its own GError
   view / `_g_error_free` / GIError prelude, both with a live throws
   wrapper (GLib's `spawn_check_wait_status`, GLibUnix's
   `set_fd_nonblocking`), compile and run in one program — `PARITY
   ok`. The emitted C mangles every declaration by module
   (`velo_user_ga___M___GIError` beside `velo_user_gb___M___GIError`,
   likewise the views and the handle releasers), so the duplication is
   textual only. Two modules is what was tested; nothing here claims
   a bound on how many.
   WIDTH RESIDUE — CLOSED by GIR7. 6a's only view fixture was
   `examples/extern_view.velo` (`struct lconv *`), whose declared
   members are `str` and `i8` only — so the view's `u32`/`i32` arms,
   the widths the binder's own throws prelude emits, had no
   member-access pin on either backend.
   `tests/system/scripts/gi_error_view.velo` is that pin: a real
   `GError` (`GQuark domain` / `gint code` / `gchar *message` — a
   32-bit pair ahead of a pointer) built with a known quark and read
   through the view, wired into the runtime-extern parity block behind
   `_have_glib_dev()` plus an absolute-expectation diag row (parity
   cannot see a wrong answer both backends agree on; the diag row
   cannot see an offset model only the VM walks). Teeth MEASURED:
   `domain: u64` makes the VM read `domain|code<<32` (a pointer-derived garbage value, e.g. 1761753472, / 0 /
   False) against native's 42 / 4 / True — parity exit 5; `code: i64`
   is the same story one field along. Clean under
   `tools/parity-asan.sh`. The fixture spells `g_quark_from_string`,
   not the `_static_string` sibling GLib's docs prefer: velo hands the
   C side bytes IT owns, so the non-copying variant would leave the
   quark table pointing at freed memory.
   The other two fences are unchanged and re-confirmed in place. A
   VOID throws return still skips — `gi_bind_selftest.sh`'s
   `clear_error` arm, re-run green. A throwing METHOD never reaches
   the throws logic at all: `is_method` fires first in
   `tools/gi_bind.velo` (`# skipped: … (a method — needs the instance
   arc)`), so the throws side has nothing to add, and that guard stays
   unpinnable by this walk shape — at NAMESPACE level `is_method` is
   censused as never firing.
7. **Signals/callbacks** — velo tasks as handlers.
8. **GMainLoop + a GTK hello-world** — SHIPPED, and not by the shape
   this line predicted: the demo runs on the COOPERATIVE PUMP (its own
   section below), not the tier; the mainloop-on-the-tier half shipped
   with 7a for the headless case. GTK4-NATIVE then gave it a GTK 4
   twin that COMPILES and RUNS natively, and found the generator arc's
   first forcing customer along the way (`gtk_window_*` is typed on
   `GtkWindow *` while `gtk_window_new` returns `GtkWidget *`).

## The slice-2 open questions — ANSWERED (2026-08-21, above)

- Program-splice vs loader-module vs generation: GENERATION — the
  module shape users want falls out of an ordinary generated module,
  and the DECL trap is never entered.
- Version pinning: the generated file is the pin.
- Admission per slice: the tool SKIPS with a printed reason — the
  CG_DECLINE / `--why-not-native` convention applied to generation.

## Slice 7 — callbacks — DESIGN: callbacks are CHANNEL SENDS

The census row's question is what a velo "callback" IS when C invokes
it — a GObject signal fires on the MAINLOOP'S thread. Under the
dedicated extern tier that thread is a velo-ATTACHED scheduler thread
(each tier runner binds itself in `velo_engine_run` —
`src/velo/core/extern_tier.h`), monopolized by a job that never yields
it back: velo-attached, but no velo task will ever run on it again.
That attachment is load-bearing below — it is what entitles the thread
to the pipeline's send machinery at all (`velo_task_send` refuses a
thread with no scheduler id).

The rejected model is direct execution: running velo code inside the C
callback. The VM cannot re-enter on a foreign thread (the interpreter
task lives on its scheduler; re-entry would need a second execution
context and a locking story the share-nothing architecture exists to
avoid), and a native task body needs the task machinery (arena, fault
latch, park states) that does not exist mid-C-callback. PyGObject and
Gjs accept re-entrancy because they are single-threaded dynamic
runtimes; velo is neither.

The velo-shaped model: **a callback is a C STUB that packs its event
into an envelope and forwards it to a velo channel via the chan HOST,
then returns a bind-time constant.** No velo code executes on the
callback thread. The one sanctioned cross-thread channel operation in
this runtime is `velo_chan_host_send` (`include/velo/chan_host.h`) —
a remote thread may do exactly that and NOTHING else with a chan (the
read-only predicates included: they race the home core's writes). So
the stub's send rides the chan host + SPSC bus. No new synchronization
PRIMITIVE is built — but the chan host has zero lang-layer consumers
today (only `tests/integration/test_chan_host.c`), so minting the host
task on the chan's home scheduler, its teardown ordering, and a
velo-visible surface for its counters are all part of THIS slice's
work, in both backends. Velo code consumes events as an ordinary
`recv` loop on a velo scheduler — supervision, cancellation and
deadlines over GUI events come free (backpressure does not; see the
overflow contract). The same pump serves callbacks from any
VELO-ATTACHED thread; a genuinely foreign thread (a GLib worker-pool
thread) has no scheduler id and cannot send — a 7b-or-later gap,
recorded, not solved here. The runtime route for it now exists: attach
the thread as a sender, and hold the target alive with
`velo_foreign_producer_hold`/`_release` (`foreign_producer.h`) for as long
as the registration can fire. The 7a stub takes no hold: its envelope
lives until run teardown with no per-registration release (no
`GDestroyNotify` is bound), so a hold there would leak and spin the engine.

Consequences, recorded as the contract:

- **What crosses is DATA, not code.** In 7a the payload is ONLY the
  caller-chosen discriminant (a chan slot is one int64) — a
  GSourceFunc tick carries no arguments, so nothing is lost. Whether
  the envelope generalizes to carry marshalled callback ARGUMENTS
  (scalars, handles) is exactly what the signals slice decides; the
  contract here does not promise it.
- **The return value is a CONSTANT declared in the binding**, because
  nothing velo runs synchronously inside the C call. GIR records the
  return TYPE, never the desired VALUE, so the constant is the binding
  author's choice and the generator needs a per-API rule. The fence
  this draws: any callback whose return MEANS something per event is
  out of scope — qsort's comparator, filter predicates, and notably
  GLib's own most common signal class, the `gboolean`
  handled/stop-emission convention (`::delete-event`,
  `::key-press-event`, every boolean-accumulator signal): a constant
  TRUE makes a window unclosable, a constant FALSE silently declines
  handling. 7b must skip-with-reason on boolean-returning signals
  until a real answer exists.
- **Overflow = drop, loudly, at the HOST's real failure mode.** The
  host's own posture under a full bounded chan is backpressure (a
  16-slot deferred buffer, then the mailbox backs up and
  `velo_chan_host_send` returns false); a GLib callback thread must
  never block or retry-loop, so the STUB treats a false return as a
  dropped event and bumps a counter. The host already counts
  (`forwarded` / `deferred_full` / `dropped`) — giving those a
  velo-visible surface is part of the slice. Sizing the chan is the
  program's control. Rejected alternatives, so they are not
  re-derived: a bounded block-with-deadline on the callback thread
  (stalls the GUI — the very stall the tier exists to prevent), and
  an unbounded chan (the default `Chan()` — it turns a hostile event
  rate into unbounded heap growth plus a malloc on the callback path;
  the binding REQUIRES a bounded chan).
- **Lifetime, stated with the hazard forward.** The heap envelope
  (chan pointer + discriminant) is owned by the registration, so v1
  binds the `_full`/`_data` variants that carry a `GDestroyNotify`
  (plain `g_timeout_add` has none — the envelope would leak on source
  removal). The exposure that remains is ORDERING: a chan freed while
  a registration lives is a use-after-free from the callback thread,
  and the chan-host teardown contract (stop remote senders, terminate
  AND join the host, only then free the pool) is unachievable while a
  mainloop that never returns holds the tier — one more reason 7a's
  loop is `runtime="complex"`, below. The deliberate-leak posture on
  the give-up edges follows the async-terminate precedent and is
  recorded, not hidden.

**7a — the implementation slice** (headless, GLib-only, both
backends): `g_timeout_add_full` + a mainloop declared
**`runtime="complex"`** — NOT noreturn, for two measured reasons: the
host engine's pairless keep-alive counts COMPLEX jobs only
(`velo_extern_job_begin` is never called on the noreturn path, so a
program whose velo side is parked on a recv would idle-exit before
the first tick — extern_tier.h's obligation 1, discharged for the
complex tier by S6a and for nothing else), and a loop the demo QUITS
is by definition not "never returns" (`g_main_loop_quit` from the
pump task — thread-safe by GLib contract — makes the extern RETURN,
which on the noreturn tier fires the mislabeled-noreturn warning that
exists to flag exactly this). Shape: spawn the pump task (recv N
ticks, then quit the loop), call the complex mainloop (the caller
parks on its future), ticks fire on the tier thread, the stub
host-sends them, the pump quits, the complex call completes, the
program ends cleanly. The 7a stub is **ONE fixed-signature static
function compiled into the runtime** (`GSourceFunc` is
`gboolean (*)(gpointer)` — the envelope carries everything), which is
what makes it identical on both backends with no emitted code.
Recorded for 7b: per-SIGNAL signatures need per-signature stubs — the
C backend can emit them; the VM cannot without libffi closures
(`ffi_prep_closure_loc` — nowhere in the tree today), so 7b's VM half
either builds closure support or declines, and that decision is 7b's,
made explicitly, not inherited silently from this section (the
backend-divergence class is this project's costliest).

The `@extern` surface: a callback slot is declared with the marker
type **`Emit[T]`** (7a: T = int). Its DERIVATION RULE, stated
explicitly because it is the opposite of `Out`'s on both axes: one
declared `Emit[T]` parameter stands for the C `(func, user_data)`
PAIR (the GLib convention), and takes TWO call-site arguments — the
`Chan[T]` and the `T` discriminant sent per event. (`Out` transcribes
one-C-param-per-velo-param and derives ZERO call-site arguments;
`Emit` collapses two C params and derives two arguments. What
transfers from the `Out` precedent is only: boundary-only marker,
meaningless and refused anywhere else, identical on both backends.)
`Emit` joins the reserved builtin type names — the slice updates
`docs/lang/naming.md`'s reserved list and adds the position rule,
`Out`-style. (Thread affinity was later RETIRED by slice 8's
cooperative pump — a GUI never calls GTK cross-thread at all.)

### 7a — AS BUILT (amendments to the design above, with reasons)

- **The call site takes ONE argument — a `(Chan[T], T)` pair — not
  two.** The argument binder is decl-indexed (`fixed[]` holds one
  argument per declaration position, walked in lockstep by all five
  bind sites); a one-slot-two-arguments derivation would thread a
  second channel through every one of them. The pair literal carries
  the same information and leaves the binder untouched. The C backend
  requires the WRITTEN pair literal (a computed pair would
  double-evaluate) — a decline names the rule.
- **Envelopes are RUN-owned, not registration-owned, and the plain
  (no-GDestroyNotify) variants are bound.** The VM's emit context and
  the emitted C's envelope chain each free at their fini, strictly
  after the loops quit — so no destroy-notify is needed and the
  `_full`-variant requirement above is superseded. The ordering
  contract stands unchanged: a source still firing past the run's end
  is the recorded hazard.
- **The stub's return constant is fixed at 1 (G_SOURCE_CONTINUE) in
  7a**; the per-API surface for choosing it lands with the signals
  slice, which is also where boolean-returning signals are fenced.
- **The one chan host per run is lazily minted on the first
  registration's scheduler and OWNED until fini** (a parked task must
  be held by more than the ready queue — the scheduler asserts it);
  fini signals TERMINATE, unregisters, and drops the reference, with
  the engine-teardown sweeps covering the never-ticked case.
- **`emit.dropped()`** (a `@native` stdlib module over one core
  aggregate both backends share) surfaces the stub's drop count. The
  HOST's generic counters (forwarded / deferred_full / dropped) stay
  per-host C fields — their velo surface moves to the signals slice,
  when per-pump reads become meaningful; the design's "part of this
  slice" claim was wider than one aggregate honestly supports.
- **The NATIVE live loop SHIPPED with GIR1** (the residue's named
  customer): a bare `-> None` `runtime="complex"` call now lowers as
  dispatch + await-DISCARD at the task top level and in a Domain body
  (extern_complex_none.velo pins both positions, compile+run parity,
  no external lib). The live GLib loop runs natively under ASan
  (21/True/0, clean); **the AUTOMATED native gate for GI programs is
  now OPEN** — GIR5 gave `--include-flags` its multi-dir answer and
  gave GLib a lib alias, so `gi_emit_ticks.velo` runs through
  `tools/parity.sh` like any other fixture (`PARITY ok`, both sides
  21/True/0/0) and sits in the runner's runtime-extern parity block
  behind a `_have_glib()` guard. Two crossing widenings rode in as
  prerequisites: an `@extern` HANDLE now crosses a spawn boundary as
  the shared pointer (byref_copy_kind's own doc always promised it),
  and a SCALAR/str binding whose initialiser mentions a channel is no
  longer treated as a chan carrier by the use-after-join gate (an
  `int` cannot carry a chan — the blanket mention-walk refused the
  whole registration shape).
  Both are PINNED as of GIR6, each with its still-refused twin beside
  it, because a widening is only readable next to what it did not
  widen:
  - `tests/system/scripts/extern_view_spawn.velo` — a `struct lconv *`
    handle passed to a spawned child that reads a `str` and an `i8`
    field through it, and read again by the parent through the same
    pointer after the join (128 / 127, `PARITY ok`, ASan clean). It is
    the libc-only twin of the live `gi_emit_ticks` pin (the `GMainLoop`
    handle the pump calls `g_main_loop_quit` through), so the widening
    keeps a pin on a box with no GLib.
  - `tests/system/scripts/extern_view_chan_elem.velo` — the same handle
    as a CHANNEL ELEMENT. It used to DECLINE (pinned as a
    `--why-not-native` row); gitea #720 lifted that: the E7 cell
    (`cross_chan_elem`) admits a handle, the envelope build
    (`push_region_copy_expr`, `ARG_COPY_NONE`) shares the pointer by value
    as the VM's typed copy does, and a `List[handle]` / a struct with a
    handle field cross by the raw slot dup / the field share. It is now a
    codegen-parity row (`lang_extern_view_chan_elem`), with
    `extern_handle_chan_native.velo` carrying the other shapes. Gitea #732
    lifted the last two VM-only shapes: `for x in ch` over a channel of
    handles (a loop-head recv park that ends on closed-and-drained) and a
    `select` capture of a handle or of a struct holding one (E6 admits a
    struct now, as E5 does), pinned by
    `extern_handle_chan_forin_select.velo`.
  - the scalar-carrier exclusion's twin is a unit row in
    `test_codegen_chan_use_after_join`: `sid: int = tag(ch, 4)` used
    after a join must LOWER (the registration shape, GLib-free), while
    the `b = Box(ch)` row beside it must still DECLINE. TEETH measured:
    with `ctype_can_carry_chan`'s scalar arm neutered to `return true`,
    the scalar row's program declines with `task does not lower` and no
    other trace — the traceless refusal the gate's comment records.

## Slice 7b — signals — DESIGN: swapped connections retire closures

GIR2 asked whether the VM needs libffi closures
(`ffi_prep_closure_loc` — nowhere in the tree) for per-signal callback
signatures, or declines signals. The answer is NEITHER, because the
channel-send model never reads a signal's arguments in v1 (the payload
is the caller-chosen discriminant — the 7a contract), and GLib itself
provides the calling convention that makes one fixed-signature stub
legal for every signal: **`G_CONNECT_SWAPPED`**. A swapped connection
invokes the handler with user_data as its FIRST argument (the instance
and the signal's own arguments trail), and connecting a handler that
ignores its trailing arguments this way is canonical GLib style — the
documentation's own example is wiring `"clicked"` straight to
`g_main_loop_quit(loop)`. So the 7a stub (`int (*)(void *)`, the
envelope first) IS a valid swapped signal handler for any signal, on
both backends, with no closure machinery and no per-signal emission.

Consequences:

- **`Emit[T]` already spells the connection.** `g_signal_connect_data`
  is an ordinary `@extern`: instance handle, detailed-signal `str`,
  the `Emit[int]` pair covering `(c_handler, data)`, a NULL-able
  destroy-notify handle, and `flags: u32` — the call site passes
  `G_CONNECT_SWAPPED` (2, ABI-frozen). Zero new language surface;
  7b's language half is a fixture and this section.
- **GIR3's return-constant question stays answered by the fixed 1**:
  a void signal's marshaller ignores the handler's return entirely,
  so the constant is inert there. The BOOLEAN-returning signal class
  (handled/stop-emission) remains fenced exactly as the slice-7
  section drew it: the generator must skip those with a reason when
  its connect-helper arc lands, and a hand binding's author owns the
  choice knowingly. Closures return to the table only when a callback
  must COMPUTE — the same line the constant-return contract already
  drew.
- **The headless round trip needs no mainloop at all**:
  `g_cancellable_new()` (Gio, a transfer-full GObject the slice-5
  machinery already knows to unref) + its `"cancelled"` signal +
  `g_cancellable_cancel`, which emits SYNCHRONOUSLY on the calling
  thread — a velo scheduler thread, so the stub's host-send is the
  ordinary local path. The signal arc and the tier arc compose but do
  not depend on each other.
- **What 7b does NOT ship**: gi_bind emitting per-class connect
  helpers (the generator arc — it needs the instance/methods arc's
  naming), argument-carrying payloads (the `Emit` generalization the
  slice-7 section reserves), and non-swapped connections (nothing
  needs one until a payload does).

### Slice 7b — AS BUILT: the round trip is pinned on BOTH backends

(The first draft recorded the GCallback conversion as a native-side
blocker; the paragraphs below record what closed it — emit_cast= — and
what remains.)

The fixture is `tests/system/scripts/gi_signal_cancel.velo`
(`lang_gi_signal_cancel`): connect swapped, `g_cancellable_cancel`,
`recv` the discriminant. Everything the design predicted holds — the
7a stub IS a valid swapped handler, no closure machinery appeared,
`is_cancelled` flips False→True, `emit.dropped()` is 0, and the whole
thing runs with NO `--extern-schedulers` and no Domain: a bare `recv`
at a plain task's top level is admitted, and the cancel-to-recv handoff
is same-thread and same-tick. `^9$` is the one discriminating
expectation, and it was checked against three neuterings that all still
exit 0 and still print True/False/0 — a bogus signal name, a deleted
cancel, and `flags=0` instead of `G_CONNECT_SWAPPED` (which hands the
stub the INSTANCE where its envelope should be, exactly the thing
swapping exists to prevent). None reaches 9.

Three things the design did not predict, all measured:

1. **Two lib aliases, not one.** `g_cancellable_*` is in libgio-2.0;
   `g_object_unref` and `g_signal_connect_data` are in libgobject-2.0.
   The VM does not notice (a `dlopen` handle searches its
   dependencies), but the LINKER refuses a symbol reached through an
   indirect `DT_NEEDED` — `DSO missing from command line`. So
   `dynlib.c` grew BOTH `gio-2.0` and `gobject-2.0` rows. Their
   INCLUDE row is glib's own list by reference (three sonames, one
   prefix: `<gio/gio.h>` and `<gobject/gsignal.h>` live under
   `/usr/include/glib-2.0`).
2. **The notify slot: `name="gpointer"`, and `None`.** The honest type
   `GClosureNotify` is REFUSED by velo, and the refusal is in the
   emitted handle pin rather than the checker:
   `velo_cghandle_ptr_<T>` assigns the handle to a `const void *`, and
   ISO C forbids that for a FUNCTION pointer (`-Wpedantic`, fatal under
   the parity cflags). `gpointer` is an object-pointer typedef, passes
   the pin, and a `None` argument lowers to a bare `NULL` that any
   pointer slot — function-pointer slots included — accepts. So the
   slot the slice expected to be the hard one is solved.
3. **THE CALLBACK slot is the blocker, and it is fundamental.**
   GObject types every signal handler as `GCallback`
   (`void (*)(void)`); the 7a stub is `int (*)(void *)`. Passing one
   for the other is an incompatible-pointer-type error, and GLib's own
   answer is the `G_CALLBACK()` CAST — which the emitter cannot write,
   because only the header knows the target type name and ISO C has no
   way to spell "the type of parameter N of this function". 7a's
   `g_timeout_add` lowers only because `GSourceFunc` IS
   `int (*)(void *)` exactly; that was luck, not a property of the
   design. Isolated to this one argument: a probe binding of
   `g_cclosure_new` (`Emit` + notify, no `str`) emitted a correct
   fan-out and a clean `NULL`, and the ONLY compile error was the
   `GCallback` conversion.

   CLOSED in this same slice, with the DECLARATION-side surface:
   **`emit_cast="GCallback"`**, an `@extern` string kwarg like `name=`
   — the cast belongs to the C prototype's slot, and the binding
   author can spell what ISO C cannot. The call-site emitter (and the
   marshalling WRAPPER's new Emit fan-out — the latent collapse found
   above became live the moment a `str` parameter forced the wrapper)
   applies it to the stub; the VM ignores it (libffi passes pointers
   regardless); the checker refuses it on a declaration with no Emit
   parameter. A GSourceFunc-typed slot still needs no cast (the fn
   param carries the stub's real type). TWO residues remain, both
   recorded: a wrapper-forced binding whose OTHER slot is a function
   pointer (connect_data's GClosureNotify) still cannot lower — the
   fixture crosses the signal NAME as a g_strdup'd `char *` HANDLE so
   no wrapper exists and `None` reaches the notify slot as the literal
   NULL ISO C accepts; a general PER-PARAMETER cast surface waits for
   the generator arc's real demand. With both, the fixture is
   parity + ASan green through the standard tooling and rides
   rt_cases behind the dev-header guard.

A fourth finding, latent and not on this fixture's critical path: an
`Emit` parameter on an extern that ALSO needs a marshalling wrapper (a
`str` param — `g_signal_connect_data`'s detailed-signal is one) emits
an extwrap whose signature collapses the pair into a single `int64_t`
while the CALL SITE fans it out into two arguments. That is
uncompilable C behind a green `--emit-c` — the gate/emitter drift
class. No shipped program reaches it (7a's `g_timeout_add` takes no
`str`), and it is invisible from the VM. It wants either the fan-out
arm in `emit_extern_wrappers` or a `CG_DECLINE` in the gate; it should
be fixed with, or before, the cast surface above, since the two meet on
the same declaration.

## Slice 8 — GTK — the COOPERATIVE PUMP retires thread affinity

The census kept thread affinity open: GTK requires every call on one
thread, the tier's mainloop monopolizes a different OS thread than the
velo code that built the widgets, and `g_idle_add` marshalling was the
assumed answer. The shipped answer is simpler and stays entirely
inside the share-nothing model: **do not use the tier for GUIs at
all**. GTK is single-thread-confined, and velo has a thread whose only
job is running cooperative tasks — so the GUI task OWNS GTK on the
main scheduler thread and pumps the loop itself:

    while running:
        _iterate(None, True)     # g_main_context_iteration: process
                                 # ONE event (the timeout tick, a
                                 # click), blocking until one arrives
        time.sleep(1)            # a velo park: the chan HOST gets its
                                 # slice and forwards queued events
        ...recv what the stubs sent...

Every GTK call — construction, connection, iteration, destruction —
happens on the one thread GTK saw first; the Emit stubs fire inside
`_iterate` ON that thread (the local host-send path); the `sleep`
park is what hands the scheduler to the host task between events —
BETWEEN them only: a blocking iteration monopolizes the scheduler
thread (and every task on it) for the whole wait, and the runtime's
slice watchdog WARNs on each such turn (expected output of the demo's
row; a GUI program sharing its scheduler with latency-sensitive tasks
wants may_block=False plus its own pacing). The
tier (`runtime="complex"` + `g_main_loop_run`) remains the right shape
for a HEADLESS event source a program wants to run *beside* its own
work (7a's shape); a GUI, whose events the program exists to consume,
wants the pump. `g_idle_add` marshalling is not needed by either and
stays unbuilt.

AS BUILT (`tests/system/scripts/gtk_hello.velo`, the issue's demo):
gtk_init_check → a window, shown; its `"destroy"` signal wired
channel-ward through 7b's swapped connection (the close button is the
interactive path); a 7a `g_timeout_add` as the self-quit clock; the
pump keyed on `len(events)` under a budget — NOT on an iteration
count: a freshly shown window emits a burst of display events and a
blocking iteration returns on ANY event, so counting iterations
counted the burst and never the clock (probe-measured: recv parked,
the engine idle-exited with a zeroed result — the pump-loop condition
IS the design's subtlety); the tick recv'd; the window destroyed;
`emit.dropped() == 0`. On a box with no display,
`gtk_init_check` returns false (T-BOOL) and the fixture reports the
same final line — self-skipping, so the row is gate-safe everywhere.
GTK 3 is dlopen'd by SONAME (`libgtk-3.so.0`) and gets no alias, for
the reason the GTK4 section below spells out: an alias buys a `-l` and
an `-isystem`, and this box's GTK 3 is runtime-only. That is also why
THIS demo stays VM-run — and why a GTK 4 twin was written to carry the
native leg (see GTK4 AS BUILT below). `len(<Chan>)` — the pump condition's
own key, and the second reason as first recorded — SHIPPED as
LEN-CHAN: the gate admits a CT_CHAN argument and the emitter lowers it
to `(int64_t)velo_chan_len(<ch>)`, the same core accessor the VM's
`nat_len` calls, so both backends answer the BUFFERED count from one
implementation (pinned by the `native_len_chan` codegen-parity case,
which also carries an absolute expectation — agreement alone cannot
see a shared wrong answer). MEASURED after that landed:
`velo --emit-c --why-not-native tests/system/scripts/gtk_hello.velo`
prints no decline at all and emits C, so the demo now lowers fully;
whether that C *builds* is untested here for the header reason above.
The prototype worry was never one of the reasons: `gpointer` into
`int *`/`char ***` slots converts implicitly, so gtk_init_check would
compile.
The container-add class (GtkContainer* vs GtkWidget* — C prototypes
typed per GTK class where velo sees distinct handles) is the
GENERATOR arc's per-parameter cast question, deliberately not solved
for a demo that does not need it.

### GTK4 AS BUILT — the native leg, on a box that HAS the headers

The paragraph above ends on "whether that C *builds* is untested here",
and that gap is now closed — not for GTK 3, which stays runtime-only on
this box and therefore stays the VM-posture fixture, but for a GTK 4
twin beside it: **`tests/system/scripts/gtk4_hello.velo`**, whose
emitted C is compiled against the real `<gtk/gtk.h>`, linked, and RUN
(a window really flashes) and diffed against the VM by
`tools/parity.sh`. Both keep their fixtures: the pair is the point —
one library the box can only *open*, one it can also *compile*, and
the alias table's runtime-name-first rule is the same rule for both.

**What compiled natively.** Everything the GTK 3 demo does, minus one
call. `gtk_init_check` → a window → the `"destroy"` signal on 7b's
swapped connection → the 7a `g_timeout_add` clock → the
`len(events)`-keyed pump → the tick recv'd → `emit.dropped() == 0`.
Both sides print `7 / True / True / 0 / gtk4 demo ok`. Two GTK 4 API
changes each *removed* a dodge rather than adding one: `gtk_init_check`
is `(void)` in GTK 4, so the one-`gpointer`-does-double-duty handle
loses its `int *`/`char ***` half and now covers only the
`GClosureNotify` slot; `gtk_window_new` is `(void)` too, so the
ABI-frozen `GTK_WINDOW_TOPLEVEL` literal is gone.

**What the per-class cast residue still fences, PROBED not assumed.**
GTK 4 types its window API on `GtkWindow *` while `gtk_window_new`
returns `GtkWidget *` — the GtkContainer problem of the paragraph
above, unchanged in 4 and now on the *mandatory* path rather than an
optional one. Declaring the binding with a `Widget`-typed parameter
anyway (option (a): let the C prototype mismatch surface honestly) was
tried first and the compiler rejected it exactly as hoped:

    error: passing argument 1 of 'gtk_window_present' from
           incompatible pointer type [-Wincompatible-pointer-types]
    error: passing argument 1 of 'gtk_window_destroy' from
           incompatible pointer type [-Wincompatible-pointer-types]

So both window-typed calls are fenced, and the fixture routes around
each:

- **show** — `gtk_widget_set_visible(GtkWidget *, gboolean)` takes the
  widget type directly and is the documented GTK 4 replacement for the
  deprecated `gtk_widget_show`. No cast needed, so the demo shows its
  window natively.
- **teardown** — there is NO widget-typed destroy in GTK 4
  (`gtk_widget_destroy` is gone; `gtk_window_destroy` is
  window-typed), so the demo takes option (b): it does not destroy
  explicitly, and process exit reclaims the toplevel. This is a
  DEMO's licence, not a pattern — a real program keeping windows in a
  loop needs the cast, which is the generator arc's job.

The generator arc therefore has its first *forcing* customer: on GTK 4
the per-parameter cast is not a nicety for containers, it is what a
window's whole lifecycle is typed on.

**The `gtk-4` alias, companions as probed.** `lib="gtk-4"` earns
`-lgtk-4` and NINE `-isystem` dirs. The set is MEASURED, not
transcribed: `pkg-config --cflags gtk4` prints SEVENTEEN on this box,
and the nine were derived by compiling the demo's emitted C and adding
one companion group each time the compiler named a marker header.

| group | marker | why `<gtk/gtk.h>` reaches it |
|---|---|---|
| gtk-4.0 (primary) | `gtk/gtk.h` | the declaration's own header |
| glib-2.0 | `glib.h` | shared BY REFERENCE with the glib rows |
| glib libdir | `glibconfig.h` | generated, arch-spelled |
| cairo | `cairo.h` | `gdk/gdktypes.h` |
| pango-1.0 | `pango/pango.h` | `gdk/gdktypes.h` |
| harfbuzz | `hb.h` | `pango/pango-coverage.h` |
| gdk-pixbuf-2.0 | `gdk-pixbuf/gdk-pixbuf.h` | `gdk/deprecated/gdkpixbuf.h` |
| graphene-1.0 | `graphene.h` | `gsk/gsktypes.h` |
| graphene libdir | `graphene-config.h` | generated, arch-spelled — glibconfig's twin |

The eight pkg-config names with no row (fribidi, freetype2, libpng16,
pixman-1, glycin-2, libmount, blkid, sysprof-6) are wanted by pango's
and gdk-pixbuf's *implementations*, not by anything the public header
reaches; each would be one more chance at a confidently-wrong prefix
for no compile that needs it. GTK 3 deliberately gets NO alias: an
alias buys a `-l` and an `-isystem`, and a runtime-only GTK 3 can use
neither. `inc_gtk4_nine_dirs` (exact stdout) pins the count and the
order; `test_dynlib` pins the spellings and the by-reference sharing.

**Three things this leg cost that no amount of reasoning would have
found** — each one the compiler or the kernel telling us, which is the
gate-lifting discipline working as advertised:

1. **`-isystem`, not `-I`.** GTK 4.22's own
   `<gtk/gtkaccessiblehypertext.h>` ends a `G_DECLARE_FINAL_TYPE` with
   a stray `;`, which `-pedantic-errors` makes fatal. A diagnostic
   inside somebody else's header is not a message about the emitter —
   which is the stated premise of the whole `codegen_parity.cflags`
   warning policy — so `velo --include-flags` now prints `-isystem`
   for every alias. The JOINED spelling (`-isystem<dir>`) keeps the
   one-argv-token-per-line contract callers build argv lists from.
2. **`tools/parity.sh`'s file cap was killing GUI programs.** Its
   `ulimit -f` was 64 MB, sized against "the largest legitimate
   emission". But RLIMIT_FSIZE bounds every file the PROGRAM UNDER
   TEST writes, `ftruncate` included, and Mesa reserves a SPARSE 1 GiB
   memfd for its renderer: `ftruncate(17, 1073741824) = -1 EFBIG`,
   then SIGXFSZ, rc 153 on both sides. (parity.sh correctly refused to
   call two identical deaths agreement.) Sparse — so the tmpfs the cap
   protects was never at risk. The bound is now `VELO_PARITY_FILE_MB`,
   defaulting to 2048 like its memory sibling.
3. **The GUI stack leaks, and it is not ours.** A GTK program that has
   drawn one window leaks ~250 KB in ~5700 objects by LSan's reckoning
   — fontconfig's font-set cache, pango's shapers, GTK's class and
   theme globals, all one-time caches those libraries never free.
   `tools/lsan.supp` names those modules and is **opt-in**: no ctest
   gate references it, the ASan rungs stay unsuppressed, and glib and
   gobject are deliberately absent from it (their frames are interior
   to GTK-rooted stacks, and suppressing them would blind the gi_*
   fixtures that actually own `g_strdup`/`g_free` pairs). Teeth-checked
   by planting a 1234-byte velo-side leak, which LSan still reports
   with the file loaded.

**And the row asymmetry, measured rather than argued.** Planting the
wrong tick payload (`(events, 5)` for `(events, 7)`) fails
`lang_gtk4_hello` — its `^7$` is the one discriminating pattern — and
`parity_gtk4_hello` still PASSES, because both backends agree on the
wrong answer. That is the same lesson `native_len_chan` carries and
the reason the demo needs both rows: parity is the layout/compile
check, the diag row is the absolute expectation.
