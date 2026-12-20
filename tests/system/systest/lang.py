# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""System-test groups for domain.velo programs on the VM: lang and diag.

LANG_TEST_CASES (every example/script run against its expected output; the
rows live in lang_rows.py) and
LANG_DIAG_TEST_CASES (compile-time diagnostics, their severities and
promotion), the NEEDS_* platform/library row sets both tables are filtered by,
and the --shard=K/N row filter (SHARD_INDEX/SHARD_COUNT, set by
run_tests.py's main()). Moved verbatim out of tests/system/run_tests.py.
"""

import os
import subprocess
import re
import shutil
import tempfile
from pathlib import Path

from . import common
from .common import (SCRIPT_DIR, TEXT_UTF8,
    missing_patterns, run_capped, t, timeout_note)

from .lang_rows import LANG_TEST_CASES
from .lang_shell import SHELL_VIEW_CASES


# The three compile-time diagnostic severities and the flags that promote them.
# diagnostics.velo raises one note (an undocumented task) and one warning (a call
# to a @deprecated task) and otherwise prints 3. Promoting a severity must REJECT
# the program: the diagnostic is reported as an `error:`, the exit code is 1, and
# the result is never printed — the program does not run at all.
# (name, lang_file, args, required_regexes, forbidden_regexes, expect_rc)
LANG_DIAG_TEST_CASES = [
    # --- `--emit-module` (EMB3) CLI arms -------------------------------
    # The MODE-EXCLUSION refusal. It became a 3-way sum when
    # --emit-module landed, and all three write C to stdout, so the
    # losing flag would look like it had run. Nothing else at any level
    # walks this line.
    ("emit_module_excludes_emit_c", "diagnostics.velo",
     ["--quiet", "--emit-module", "--emit-c"],
     [r"--emit-c, --emit-lib and --emit-module all write C to"],
     [r"#include"], 1),
    # The POSITIVE arm beside it, because a mode that refused
    # everything would satisfy the row above: the manifest symbol is
    # the file's stem, which is the whole naming rule.
    ("emit_module_emits_a_manifest", "diagnostics.velo",
     ["--quiet", "--emit-module"],
     [r"VELO_MODULE\(diagnostics, ", r'\{"main", velo__module_diagnostics_main_make\}'],
     [], 0),
    # gitea #1430 P5: `cuda` moved to `gpu.cuda`; the old name resolves to it
    # and warns at each import (a loader rename row) until 0.2.0, and a
    # promoted warning refuses the build.
    ("cuda_import_renamed_warns", "cuda_renamed.velo", ["--quiet"],
     [r"cuda_renamed\.velo:7:1: warning: module 'cuda' is deprecated: "
      r"renamed to gpu\.cuda; write `from gpu import cuda` \(the old name "
      r"is removed in 0\.2\.0\)",
      r"cuda_renamed\.velo:8:1: warning: module 'cuda' is deprecated: "
      r"renamed to gpu\.cuda; write `from gpu\.cuda import \.\.\.`",
      r"^7\n9\nCudaSource\.NVRTC$"], [r"error:"], 0),
    ("cuda_import_renamed_promoted", "cuda_renamed.velo",
     ["--quiet", "--warnings-as-errors"],
     [r"error: module 'cuda' is deprecated: renamed to gpu\.cuda"],
     [r"^7$"], 1),
    ("velo_import_renamed_warns", "velo_renamed.velo", ["--quiet"],
     [r"velo_renamed\.velo:9:1: warning: module 'velo' is deprecated: "
      r"renamed to velo\.core; write `import velo\.core as velo` \(the old "
      r"name is removed in 0\.2\.0\)",
      r"velo_renamed\.velo:10:1: warning: module 'velo' is deprecated: "
      r"renamed to velo\.core; write `from velo\.core import \.\.\.`",
      r"^TaskPriority\.HIGH\nTaskPriority\.HIGH\nTaskPriority\.LOW\nTrue$"],
     [r"error:", r"velo_renamed\.velo:11:"], 0),
    ("velo_import_renamed_promoted", "velo_renamed.velo",
     ["--quiet", "--warnings-as-errors"],
     [r"error: module 'velo' is deprecated: renamed to velo\.core"],
     [r"^TaskPriority"], 1),
    ("diag_reported_and_runs", "diagnostics.velo", ["--quiet", "--print-result"],
     [r"warning: task 'double' is deprecated: use twice instead",
      r"note: task 'helper' has no docstring", r"^3$"], [r"error:"], 3),
    ("diag_warnings_as_errors", "diagnostics.velo",
     ["--quiet", "--warnings-as-errors"],
     [r"error: task 'double' is deprecated",
      r"note: task 'helper' has no docstring"], [r"^3$"], 1),
    ("diag_notes_as_errors", "diagnostics.velo",
     ["--quiet", "--notes-as-errors"],
     [r"error: task 'helper' has no docstring",
      r"warning: task 'double' is deprecated"], [r"^3$"], 1),
    # Both promoted: every diagnostic reports as an error.
    ("diag_both_as_errors", "diagnostics.velo",
     ["--quiet", "--warnings-as-errors", "--notes-as-errors"],
     [r"error: task 'double' is deprecated",
      r"error: task 'helper' has no docstring"],
     [r"^3$", r"warning:", r"note:"], 1),
    # --- REACHABILITY PRUNING (gitea #166, DEC-LOAD-1) ------------------
    # An import is a SCOPE, not a dependency statement, and the emitted C
    # now says so. prune_edges.velo reaches one declaration per edge kind
    # the walk has to follow and prune_lib.velo declares a never-reached
    # twin beside each; every twin's name carries the marker `zzq`, which
    # appears nowhere else in either fixture, so ONE forbidden pattern
    # catches any twin that leaks through. The required patterns are the
    # other direction and the harder one — a REACHED declaration that got
    # pruned. They are the mangled symbols themselves rather than the velo
    # names, because that is what an undefined-symbol link error would be
    # about.
    #
    # The reached half is ALSO pinned by the program running on both
    # backends (LANG_TEST_CASES' lang_prune_reachability_edges row, which
    # the codegen-parity suite compiles and diffs against the VM) — this
    # row is what a plain `--emit-c` can see that a run cannot: that the
    # unreached half is gone.
    ("prune_drops_unreached_declarations", "prune_edges.velo",
     ["--quiet", "--emit-c"],
     [r"velo_user_prune_lib___M___reached_plain",
      r"velo_user_prune_lib___M___reached_dotted",
      r"velo_user_prune_lib___M___reached_spawned",
      r"velo_user_prune_lib___M___reached_from_defer",
      r"velo_user_prune_lib___M___reached_from_match",
      r"velo_user_prune_lib___M___reached_in_dead_arm_sibling",
      r"velo_user_prune_lib___M___reached_fallible",
      r"velo_user_prune_lib___M___reached_dispatch",
      r"ReachedErr", r"ReachedImpl", r"ReachedDunder", r"ReachedDerived",
      r"SumVarA", r"SumVarB"],
     [r"zzq", r"Zzq"], 0),
    # THE CHECKER STILL CHECKS EVERYTHING. Pruning runs after the check and
    # narrows only what a BACKEND is handed, so a type error in a
    # declaration nothing reaches is still an error — on the run path and
    # on the emit path alike. Without this, "prune it and the error goes
    # away" would be an invisible way for an imported module to stop being
    # compiled at all.
    ("prune_unreached_type_error_still_reported", "prune_badlib_app.velo",
     ["--quiet"],
     [r"prune_badlib\.velo:\d+:\d+: error: returning str from a task "
      r"declared to return int"], [r"^1$"], 1),
    ("prune_unreached_type_error_stops_emit", "prune_badlib_app.velo",
     ["--quiet", "--emit-c"],
     [r"error: returning str from a task declared to return int"],
     [r"#include"], 1),
    # The `http` -> `tls` case the issue was filed on, in its emitted-C
    # half (the link-line half is in run_link_libs_tests): a plaintext
    # consumer of `http` must carry no TLS at all. `velo/tls.h` is the
    # exact spelling the emitted C would `#include` and the one
    # program_binds_tls keys on, so it is what the row forbids.
    ("prune_http_plaintext_emits_no_tls", "prune_http_plain.velo",
     ["--quiet", "--emit-c"],
     [r"velo_user_http___M___serialize_response"],
     [r"velo/tls\.h", r"velo_tls_", r"TlsConn"], 0),
    # ...and its positive arm, so "no TLS anywhere, ever" cannot pass the
    # row above.
    ("prune_tls_user_emits_tls", "prune_tls_user.velo",
     ["--quiet", "--emit-c"], [r"velo/tls\.h", r"velo_tls_"], [], 0),
    # --emit-c honours the policy too: a promoted diagnostic emits no C.
    ("diag_emit_c_rejected", "diagnostics.velo",
     ["--quiet", "--emit-c", "--warnings-as-errors"],
     [r"error: task 'double' is deprecated"], [r"#include"], 1),
    # THE S6b DISPATCH ROWS (scheduler-scale; FFI-gated via
    # NEEDS_FFI_DIAG). The requires-tier row is the DISCRIMINATION that
    # the dispatch path is really taken: an inline fallback would succeed
    # without a tier, and "never an inline fallback" is the design's own
    # sentence — so rc 1 + the named error IS the feature's teeth. The
    # dispatch row proves the round trip (marshal on the caller, raw call
    # on the tier thread, park, resolve, resume with the value); the
    # noreturn row proves BOTH halves of fire-and-forget — main continues
    # immediately AND the process still exits (the tier teardown SKIPS
    # joining a never-returning thread; losing that skip turns this row
    # into a 10 s timeout, plant-verified).
    ("lang_extern_complex_dispatch", "extern_complex_dispatch.velo",
     ["--quiet", "--extern-schedulers", "1"],
     [r"dispatched ok"], [], 0),
    ("lang_extern_complex_requires_tier", "extern_complex_dispatch.velo",
     ["--quiet"],
     [r"no dedicated scheduler is free", r"--extern-schedulers"],
     [r"dispatched ok"], 1),
    ("lang_extern_noreturn_mainloop", "extern_noreturn_mainloop.velo",
     ["--quiet", "--extern-schedulers", "1"],
     [r"main continues"], [], 0),
    # THE S7a NATIVE HALF: a noreturn call LOWERS — the emitted C names
    # the core dispatch primitive (the wiring, strstr-style) and
    # compiles under the parity suite's own flags (--emit-c --check;
    # "--emit-c exits 0 on C that does not compile" is the recorded
    # enabling condition this closes). The RUN half is parity-proven
    # in-slice (VELO_EXTERN_SCHEDULERS=1 tools/parity.sh on this
    # fixture: PARITY ok, both "main continues"/rc 0) — the corpus
    # story lands with S7b.
    # The pattern is the CALL SHAPE (`velo_extnrt_...(velo__err)`), not
    # the primitive's name: the wrapper DEFINITION names the primitive
    # even when the call site is broken — a planted call-site neuter
    # (direct-calling the mainloop inline, the hang) kept a
    # primitive-name pattern green, so the name alone certifies only
    # that a wrapper exists, not that anything calls it.
    ("lang_extern_noreturn_lowers", "extern_noreturn_mainloop.velo",
     ["--quiet", "--emit-c"],
     [r"velo_extnrt_\w+\(velo__err\)"], [], 0),
    ("lang_extern_noreturn_compiles", "extern_noreturn_mainloop.velo",
     ["--quiet", "--emit-c", "--check"],
     [], [], 0),
    # The STRUCT-METHOD caller, deliberately self-less (review Blocker:
    # the fallible-latch call scan missed method containers, emitting
    # velo__err into a function that never declared it — and a `self.`
    # read MASKS the gap by latching for an unrelated reason, so the
    # fixture must not touch self).
    ("lang_extern_noreturn_method_compiles", "extern_noreturn_method.velo",
     ["--quiet", "--emit-c", "--check"],
     [], [], 0),
    # THE S7b COMPLEX NATIVE HALF: a direct-binding complex call LOWERS.
    # Two call-shape patterns (the S7a lesson — a definition also names
    # things; only the CALL shapes discriminate the wiring): the
    # dispatch (`velo_extcpx_...(velo__err`) and the REGISTRY park
    # (`velo_future_await(velo__self` — a tier thread sends no mailbox
    # message, so a BLOCK_RECEIVE park strands the caller forever;
    # measured before the registry variant existed: the task freed at
    # its own park and the driver printed the zeroed result). The RUN
    # half is parity-proven in-slice (PARITY ok + ASan clean + Domain
    # and 3-dispatch probes + 30/30 soak).
    ("lang_extern_complex_lowers", "extern_complex_dispatch.velo",
     ["--quiet", "--emit-c"],
     [r"velo_extcpx_\w+\(velo__err",
      r"return velo_future_await\(velo__self"], [], 0),
    ("lang_extern_complex_compiles", "extern_complex_dispatch.velo",
     ["--quiet", "--emit-c", "--check"],
     [], [], 0),
    # The review Blocker's pin: declared-but-UNCALLED complex externs with
    # signatures the gate refuses — `-> None` and a str RETURN (the
    # original str-PARAM sibling GRADUATED when S7b-3 admitted str args
    # and its wrapper correctly began emitting, which flipped this row
    # red: a fixture that pins a FENCE must be re-read at every lift).
    # The wrapper emitter used to emit for EVERY complex declaration —
    # bypassing the call gate's fences it never read — so the None one
    # produced an invalid void cast behind a green --emit-c. The shared
    # signature authority (complex_extern_signature_ok, read by gate AND
    # emitter) skips their wrappers; this row holds the emitted C to the
    # compile bar, and the absence pattern proves the SKIP.
    # GRADUATED (GIR1): the `-> None` half of the fence LIFTED — a void
    # complex extern is a legal statement-position callee now, so its
    # wrapper EMITS (and compiles: the --check half is the assertion
    # that used to fail on the void-cast). The str-RETURN sibling stays
    # behind the fence, wrapper-less — the forbid pattern narrowed to
    # exactly it.
    ("lang_extern_complex_uncalled_compiles", "extern_complex_uncalled.velo",
     ["--quiet", "--emit-c", "--check"],
     [], [r"velo_extcpx_never_called_str"], 0),
    # SF1's pin: a HANDLE-returning complex extern. A complex future
    # carries the RAW 8-BYTE result, never the {value, region} pair a
    # velo child's by-ref return rides — before the registry-park guard
    # forced the scalar read, the handle routed to the 16-byte region
    # read of an 8-byte fulfil. The run half is parity-proven (see the
    # runtime-extern parity block in run_codegen_parity_tests).
    ("lang_extern_complex_handle_compiles", "extern_complex_handle.velo",
     ["--quiet", "--emit-c", "--check"],
     [], [], 0),
    # S7b-3: a str argument to a complex extern lowers — deep-copied into
    # the job's block (velo__extern_strdup), freed by the trampoline
    # after the raw call. The run half is in the runtime-extern parity
    # block (PARITY ok + ASan clean, '42').
    # The strdup pattern requires the CALL SITE (`\(velo__p<i>` — the
    # helper DEFINITION spells `(const velo_cgstr *`), because the helper
    # is emitted by a declaration-keyed predicate and survives a broken
    # call site (review SF3: the definition-matching version stayed green
    # with the copy reverted to the borrow). \s* spans a formatter wrap.
    ("lang_extern_complex_str_arg_lowers", "extern_complex_str_arg.velo",
     ["--quiet", "--emit-c"],
     [r"velo__extern_strdup\(\s*velo__p\d", r"velo_extcpx_\w+\(velo__err"],
     [], 0),
    # GIR1's --check net: the domainless lone_seed position is the
    # review Blocker's whole shape (owner/futures latch without a
    # Domain to mask it) — emission alone exits 0 on the broken C.
    ("lang_extern_complex_none_compiles", "extern_complex_none.velo",
     ["--quiet", "--emit-c", "--check"],
     [], [], 0),
    ("lang_extern_complex_str_arg_compiles", "extern_complex_str_arg.velo",
     ["--quiet", "--emit-c", "--check"],
     [], [], 0),
    # CPLX-CALLEE-HANDLES: a VELO task wrapping a runtime="complex"
    # extern — the way a stdlib module actually binds one (pq.get_result
    # is the named customer) — now lowers when the handle is what
    # crosses. The caller lowers as spawn + immediate await, so the
    # handle makes two crossings the VM never makes (the spawn's
    # argument pack, the future's raw 8-byte fulfil); ABSOLUTE values,
    # and `wrote=4` is the discriminating one — a non-null word that is
    # not the same live FILE* still prints open=True.
    ("lang_extern_complex_callee_handle",
     "extern_complex_callee_handle.velo",
     ["--quiet", "--extern-schedulers", "1"],
     [r"open=True", r"wrote=4", r"rc=0"],
     [r"open=False", r"wrote=[^4]"], 0),
    # ...and the NATIVE half. `--emit-c` exits 1 on a declined program,
    # so this row IS the lowering assertion; --check holds the emitted C
    # to a real compile ("--emit-c exits 0 on C that does not compile").
    # The RUN half is the runtime-extern parity leg below.
    ("lang_extern_complex_callee_handle_compiles",
     "extern_complex_callee_handle.velo",
     ["--quiet", "--emit-c", "--check"],
     [], [], 0),
    # The DOMAIN-BODY position of the same shape. A separate row because
    # it is a separate EMITTER (codegen_async_branch.c's branch arm) reading the
    # same admission predicate — the classic gate/emitter drift seam.
    ("lang_extern_complex_callee_domain",
     "extern_complex_callee_domain.velo",
     ["--quiet", "--extern-schedulers", "1"],
     [r"open=True", r"wrote=4", r"rc=0"],
     [r"open=False", r"wrote=[^4]"], 0),
    ("lang_extern_complex_callee_domain_compiles",
     "extern_complex_callee_domain.velo",
     ["--quiet", "--emit-c", "--check"],
     [], [], 0),
    # THE NEGATIVES, and they are the reason the widening is narrow: a
    # handle and a native velo struct are BOTH CT_STRUCT at the gate, and
    # admitting the native one would be a silent divergence (spawn
    # deep-copies; the VM shares the blocked caller's reference), not a
    # crash. Pinned through --why-not-native by RULE TEXT, which is what
    # the two formerly-bare `return false`s could not offer.
    # DN1 half A: the arithmetic default arm NAMES the dunder that would make
    # the operator work. "requires numbers, got Vec2 and Vec2" told an author
    # the types they already knew and not the one thing they could do.
    ("diag_dunder_hint_arith", "dunder_hint_mul.velo", ["--quiet"],
     [r"arithmetic requires numbers, got Vec2 and Vec2 "
      r"\(or a left operand defining __mul__\)"], [], 1),
    # THE DISCRIMINATION, and the reason the hint is not just "always append a
    # dunder": both of these reach a failure arm that CAN carry a hint, and in
    # both a hint would be advice that does not work. Forbidding the phrase is
    # the assertion — the positive row above passes under a WRONG hint, so
    # these are what actually pin the rule. Both were PLANT-PROVEN rather than
    # assumed, because neither fails against HEAD (the hint simply does not
    # exist there): dropping the struct-LHS guard makes `2 * Vec2` advise
    # "defining __mul__" and fails the reflected row (measured, the runner
    # reported it); adding an __and__ row to arith_dunder_of makes the shared
    # bitwise arm advise "defining __and__" and fails the bitwise row. That
    # second plant is the realistic future defect — a dunder added to the
    # table without noticing which failure arm it shares. The extern row below
    # was plant-proven the same way (drop the struct_is_extern term and TS gets
    # advised to define __mul__).
    ("diag_dunder_hint_bitwise_silent", "dunder_hint_bitwise.velo", ["--quiet"],
     [r"'bitwise operator' requires integer operands, got Vec2 and Vec2"],
     [r"defining __"], 1),
    ("diag_dunder_hint_reflected_silent", "dunder_hint_reflected.velo",
     ["--quiet"],
     [r"arithmetic requires numbers, got int and Vec2"],
     [r"defining __"], 1),
    # The THIRD way the hint could mislead, and the one that survived the
    # first round (review finding): an `@extern` struct's layout belongs to a C
    # header, so the language FORBIDS methods on it — naming a dunder is advice
    # that cannot be taken. Checker-only, so no libffi is needed.
    ("diag_dunder_hint_extern_silent", "dunder_hint_extern_silent.velo",
     ["--quiet"],
     [r"arithmetic requires numbers, got TS and TS"],
     [r"defining __"], 1),
    # gitea #649 / naming.md R93: the bare `long` is not an @extern type
    # (the rows are c_long / c_ulong); no hidden alias.
    ("diag_extern_bare_long_unknown", "extern_long_unknown.velo",
     ["--quiet"], [r"error: unknown type 'long'"], [], 1),
    # gitea #891: the generator caps are the gate's, named, so the emitter
    # never meets a generator or a program past them.
    ("why_not_native_gen_sites", "why_not_native_gen_sites.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: g@\d+: this generator has more yield-bearing loop sites "
      r"than its step struct holds \(VELO_GEN_MAX_DSITES\)",
      r"error: the C backend cannot natively compile this program"], [], 1),
    ("why_not_native_gen_dsites", "why_not_native_gen_dsites.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: g@\d+: this generator has more yield-bearing loop sites "
      r"than its step struct holds \(VELO_GEN_MAX_DSITES\)",
      r"error: the C backend cannot natively compile this program"], [], 1),
    ("why_not_native_gen_lazy", "why_not_native_gen_lazy.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: main@\d+: more lazily-pulled generators in the program "
      r"than the step machinery holds \(VELO_GEN_MAX_LAZY\)",
      r"error: the C backend cannot natively compile this program"], [], 1),
    # gitea #1426: a mixed tuple holding a same-typed tuple whose element has no native
    # container shape (a sum) declines BY NAME, in both spellings (gitea #1341 lowers the
    # leaf-element ones).
    ("why_not_native_tuple_of_tuple_let",
     "why_not_native_tuple_of_tuple_let.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: main@\d+: "
      r"a mixed-type tuple holding a same-typed tuple",
      r"error: the C backend cannot natively compile this program"], [], 1),
    ("why_not_native_tuple_of_tuple_bind",
     "why_not_native_tuple_of_tuple_bind.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: main@\d+: a mixed-type tuple holding a same-typed "
      r"tuple",
      r"error: the C backend cannot natively compile this program"], [], 1),
    # gitea #1505: the same reason through a List position, by name; a
    # nested sequence pattern at a List position of a tuple lowers (#1278).
    ("why_not_native_tuple_list_of_tuple_let",
     "why_not_native_tuple_list_of_tuple_let.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: main@\d+: a mixed-type tuple holding a same-typed tuple",
      r"error: the C backend cannot natively compile this program"], [], 1),
    ("why_not_native_match_nested_list_position_ok",
     "why_not_native_match_nested_list_position.velo",
     ["--quiet", "--emit-c", "--why-not-native"], [], [r"decline:"], 0),
    ("why_not_native_generic_dead_arm_ok",
     "why_not_native_generic_dead_arm_ok.velo",
     ["--quiet", "--emit-c", "--why-not-native"], [], [r"decline:"], 0),
    ("why_not_native_tuple_of_tuple_mixed_ok",
     "why_not_native_tuple_of_tuple_mixed_ok.velo",
     ["--quiet", "--emit-c", "--why-not-native"], [], [r"decline:"], 0),
    ("why_not_native_none_binding_not_tuple",
     "why_not_native_none_binding_not_tuple.velo",
     ["--quiet", "--emit-c", "--why-not-native"], [],
     [r"mixed-type tuple holding"], 1),
    # gitea #1028: a signature past the mangle cap declines naming the cap,
    # never as a binding of a wider function type.
    ("why_not_native_fnsig_past_cap", "why_not_native_fnsig_past_cap.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: main@\d+: a function type's mangled signature is past the "
      r"512-byte name cap \(VELO_CG_FNSIG_MANGLE_MAX\)",
      r"error: the C backend cannot natively compile this program"],
     [r"wider function type"], 1),
    ("why_not_native_fnsig_past_cap_param",
     "why_not_native_fnsig_past_cap_param.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: \w+@\d+: a function type's mangled signature is past the "
      r"512-byte name cap \(VELO_CG_FNSIG_MANGLE_MAX\)",
      r"error: the C backend cannot natively compile this program"],
     [r"None / fallible", r"does not lower natively \(a",
      r"wider function type"], 1),
    ("why_not_native_fnsig_past_cap_return",
     "why_not_native_fnsig_past_cap_return.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: \w+@\d+: a function type's mangled signature is past the "
      r"512-byte name cap \(VELO_CG_FNSIG_MANGLE_MAX\)",
      r"error: the C backend cannot natively compile this program"],
     [r"None / fallible", r"does not lower natively \(a",
      r"wider function type"], 1),
    ("why_not_native_fnsig_past_cap_field",
     "why_not_native_fnsig_past_cap_field.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: \w+@\d+: a function type's mangled signature is past the "
      r"512-byte name cap \(VELO_CG_FNSIG_MANGLE_MAX\)",
      r"error: the C backend cannot natively compile this program"],
     [r"None / fallible", r"does not lower natively \(a",
      r"wider function type"], 1),
    ("why_not_native_fnsig_past_cap_task_value",
     "why_not_native_fnsig_past_cap_task_value.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: \w+@\d+: a function type's mangled signature is past the "
      r"512-byte name cap \(VELO_CG_FNSIG_MANGLE_MAX\)",
      r"error: the C backend cannot natively compile this program"],
     [r"None / fallible", r"does not lower natively \(a",
      r"wider function type"], 1),
    ("why_not_native_fnsig_past_cap_cond_arm",
     "why_not_native_fnsig_past_cap_cond_arm.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: \w+@\d+: a function type's mangled signature is past the "
      r"512-byte name cap \(VELO_CG_FNSIG_MANGLE_MAX\)",
      r"error: the C backend cannot natively compile this program"],
     [r"None / fallible", r"does not lower natively \(a",
      r"wider function type"], 1),
    ("why_not_native_fnsig_none_ret_past_cap",
     "why_not_native_fnsig_none_ret_past_cap.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: apply@\d+: a parameter's function type does not lower "
      r"natively \(a None / fallible / non-native position\)",
      r"error: the C backend cannot natively compile this program"],
     [r"name cap"], 1),
    ("why_not_native_render_range", "render_decline_range.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: main@8: print of a range does not lower natively",
      r"error: the C backend cannot natively compile this program"], [], 1),
    # DN1 half B. The census listed TWO unpinned spawn-copyability backstops;
    # only this one actually was. Its sibling ("this spawn argument does not
    # cross the task boundary") is already held by
    # why_not_native_spawn_arg_boundary below, and a second fixture for the
    # same rule would be maintenance with no teeth. This arm is the distinct
    # one: it is checked on the PARAM, because a struct passed to a sum
    # parameter is still CT_STRUCT at the argument node, so a check keyed on
    # the argument would miss it entirely.
    ("why_not_native_spawn_sum_uncopyable", "spawn_sum_uncopyable.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: main@\d+: a spawn argument's sum/protocol type does not "
      r"cross the task boundary \(an obj struct behind it is not "
      r"boundary-copyable\)",
      r"error: the C backend cannot natively compile this program"], [], 1),
    # gitea #767: the LONGEST protocol refusal line (15-byte edge, names cut
    # at 8 bytes, a Socket, a cut path) raised in a CHILD still ends in its
    # "(open set)" after the carried-text cut.
    ("protocol_refusal_longest_line_fits",
     "protocol_refusal_longest_line.velo", ["--quiet"],
     [r"runtime error: cannot cross the channel element: protocol Protocol "
      r"holds a Socket at Implxxxx\.<\.\.>\.abcdefgh \(open set\)"],
     [], 1),
    # gitea #768, then #1800 (DEC-ND-6): a channel send of a PROTOCOL value
    # whose implementor holds a File is the VM's run-time refusal. It used to
    # decline BY NAME; it lowers now, the copy refusing that one value (the
    # fault line is pinned on both backends by 131_protocol_refusal.velo).
    ("why_not_native_chan_send_protocol_handle_lowers",
     "chan_send_protocol_handle.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"velo_cgrefuse_proto", r"velo_user_main"],
     [r"decline:", r"cannot natively compile"], 0),
    # gitea #632 then #747: a UNIFORM-out `@extern` (`-> i32` +
    # `Out[i32]`/`Out[u8]`: a list-shaped derived return) was declined PER
    # CALL SITE (#632, after declining the whole program); since #747 the
    # CALL lowers, its wrapper returning the derived type's slot list. The
    # values are pinned on both backends by extern_abi_out_uniform.
    ("why_not_native_extern_out_uniform_called",
     "extern_out_uniform_called.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"velo_list_i64 \* velo_extwrap_out_two\(velo_error_code_t \*velo__err, "
      r"velo_arena_t \*velo__arena\)",
      r"velo_user_main"], [r"decline:", r"cannot natively compile"], 0),
    # gitea #688: was a native-decline row; the SHARED CHECKER now refuses an
    # `@extern` read as a function value (the VM's call through it returned
    # a silent 0), so both backends reject it. The native decline in
    # codegen_types.c stays as a backstop only.
    ("extern_as_value_refused", "extern_out_uniform_value.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"'out_two' is a body-less '@extern' task and cannot be used as a function "
      r"value"], [r"decline:"], 1),
    ("extern_as_value_refused_vm", "extern_out_uniform_value.velo",
     ["--quiet"],
     [r"'out_two' is a body-less '@extern' task and cannot be used as a function "
      r"value"], [], 1),
    ("why_not_native_extern_out_uniform_uncalled",
     "extern_out_uniform_uncalled.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"velo_user_main"], [r"decline:", r"cannot natively compile"], 0),
    # gitea #90 part 1: RETARGETED from a decline row. The fixture's own
    # docstring carries the argument; the short version is that the fence
    # it pinned was about ALIASING (the VM shares the callee's object, a
    # spawn deep-copies it), and async_call_inputs_alias_free — which runs
    # BEFORE the result fence — makes the two indistinguishable. `total`
    # is the DISCRIMINATING value: a crossing that copied only the
    # struct's first word still prints `n=14`. The NEGATIVE half moved to
    # codegen.velo's native_sync_call_struct_uncopyable_declines,
    # which can say the thing this row never could — that the admission is
    # the boundary-copyability PREDICATE, not a ctype test.
    ("lang_extern_complex_callee_native_ret_runs",
     "extern_complex_callee_native_ret.velo",
     ["--quiet", "--extern-schedulers", "1"],
     [r"n=14 total=22"], [r"n=14 total=14"], 0),
    # ...and the NATIVE half. `--emit-c` exits 1 on a declined program, so
    # this row IS the lowering assertion; --check holds the emitted C to a
    # real compile. The RUN half is the runtime-extern parity leg below.
    ("lang_extern_complex_callee_native_ret_compiles",
     "extern_complex_callee_native_ret.velo",
     ["--quiet", "--emit-c", "--check"],
     [], [], 0),
    # gitea #90 part 2: RETARGETED from a decline row. The old row's
    # premise — "'the body reads only' is a whole-program property the
    # gate cannot check at the call site" — was false: the callee decl is
    # resolvable AT the call site and the read-only walk is TOTAL over its
    # body (passing the bare name on is itself a mention, and declines).
    # `n` is the DISCRIMINATING value: it is the CALLER's own field read
    # back after the call. The three shapes that keep declining are pinned
    # in tests/lang_cases/codegen.velo (a callee that writes, one that
    # returns the argument, and a struct that cannot cross at all) —
    # they need no @extern, so they belong there and not here.
    ("lang_extern_complex_callee_native_arg_runs",
     "extern_complex_callee_native_arg.velo",
     ["--quiet", "--extern-schedulers", "1"],
     [r"v=7 n=7"], [r"v=0"], 0),
    # ...and the NATIVE half. --emit-c exits 1 on a declined program, so
    # this row IS the lowering assertion; --check holds the emitted C to a
    # real compile. The RUN half is the runtime-extern parity leg below.
    ("lang_extern_complex_callee_native_arg_compiles",
     "extern_complex_callee_native_arg.velo",
     ["--quiet", "--emit-c", "--check"],
     [], [], 0),
    # scheduler-scale Slice A: GRADUATED from declining. Unlike the
    # velo-CALLEE fence just above (a native struct argument to a
    # SPAWNED velo task), this is the @extern DECLARATION's own struct
    # parameter, mirroring the noreturn admission (S7b-3,
    # extern_noreturn_struct_arg.velo). This is the DIVERGENCE-CATCHING
    # fixture (DEC-CX-3, see its own docstring): `timespec_get` mutates
    # the struct it is handed, and the VM run below reads a field back
    # AFTER the call — before the fix this printed the real (nonzero)
    # wall-clock time on the VM (its post-await unmarshal wrote the
    # mutation back) while native, which never touches the caller's own
    # struct, would have printed the CONSTRUCTED value (7) unchanged —
    # a silent native-vs-VM divergence. The fix suppresses the VM's
    # struct-arg writeback on this dispatch path, so BOTH now print 7
    # (input-only, like noreturn). The fixture deliberately constructs
    # with a NON-ZERO value (review Should-fix: TS(0, 0) cannot tell
    # "left alone" apart from "zeroed"). This row runs the VM side of
    # that proof; --emit-c/--check below graduate the NATIVE lowering,
    # and the runtime-extern parity leg below (and tools/parity.sh /
    # tools/parity-asan.sh by hand, VELO_EXTERN_SCHEDULERS=1) confirm
    # native == VM — a return CHANNEL exists here, unlike noreturn, so
    # this fixture additionally gets the automated VM-run row
    # noreturn's fire-and-forget shape could never have).
    ("lang_extern_complex_native_struct_arg_runs",
     "extern_complex_native_struct_arg.velo",
     ["--quiet", "--extern-schedulers", "1"],
     [r"v=1 t\.tv_sec=7 t\.tv_nsec=11"],
     [r"t\.tv_sec=(?!7\b)"], 0),
    ("lang_extern_complex_native_struct_arg_lowers",
     "extern_complex_native_struct_arg.velo", ["--quiet", "--emit-c"],
     [r"velo__a->velo__a0\.tv_sec = \(int64_t\)velo__p0->tv_sec;",
      r"velo__a->velo__a0\.tv_nsec = \(long\)velo__p0->tv_nsec;",
      r"&velo__a->velo__a0, \(int32_t\)velo__a->velo__a1\)",
      r"velo_extcpx_\w+\(velo_error_code_t \*velo__err,"], [], 0),
    ("lang_extern_complex_native_struct_arg_compiles",
     "extern_complex_native_struct_arg.velo",
     ["--quiet", "--emit-c", "--check"], [], [], 0),
    # The ORDINARY companion (extern_complex_native_struct_arg_ordinary.velo,
    # see its own docstring, review Should-fix: swapped from a first
    # draft's thrd_sleep/<threads.h> to mktime/<time.h>, which needs no
    # libpthread and is a plain CRT export on Windows too): a native
    # struct argument the C function READS to compute its return, no
    # post-call field read on the velo side, so this row's expected
    # output is invariant to the writeback fix either way — it proves
    # the plain marshal-in path for a complex struct arg, distinctly
    # from the adversarial fixture above. `ok=True` (not the raw epoch)
    # because mktime's return is timezone-dependent; success (> 0) is
    # not, confirmed by hand across three timezones.
    ("lang_extern_complex_native_struct_arg_ordinary_runs",
     "extern_complex_native_struct_arg_ordinary.velo",
     ["--quiet", "--extern-schedulers", "1"], [r"ok=True"], [], 0),
    ("lang_extern_complex_native_struct_arg_ordinary_lowers",
     "extern_complex_native_struct_arg_ordinary.velo",
     ["--quiet", "--emit-c"],
     [r"velo__a->velo__a0\.tm_sec = \(int32_t\)velo__p0->tm_sec;",
      r"velo__a->velo__a0\.tm_isdst = \(int32_t\)velo__p0->tm_isdst;",
      r"velo__a->velo__ret\.velo__i = \(int64_t\)mktime\(&velo__a->velo__a0\);"],
     [], 0),
    ("lang_extern_complex_native_struct_arg_ordinary_compiles",
     "extern_complex_native_struct_arg_ordinary.velo",
     ["--quiet", "--emit-c", "--check"], [], [], 0),
    # scheduler-scale Slice B: GRADUATED from declining (DEC-CX-2). A
    # native (transparent) struct RESULT from a runtime="complex" '@extern'
    # now lowers, bounded by the future's inline VELO_CONFIG_PAYLOAD_MAX
    # (128) byte payload cell — see the fixture's own docstring for why
    # `lldiv_t lldiv()` (16 bytes, NOT the 8-byte `div_t` an earlier draft
    # used — review Blocker: `div_t` cannot distinguish the widened fulfil
    # from the OLD hardcoded-8 one it replaced) is the pin, with a declared
    # field order matching glibc's real member order (DEC-CX-4). This row
    # runs the VM side; --emit-c/--check below graduate the NATIVE
    # lowering, and the runtime-extern parity leg (and tools/parity.sh /
    # tools/parity-asan.sh by hand, VELO_EXTERN_SCHEDULERS=1) confirm
    # native == VM.
    # gitea #1869: a complex struct result bound to a sum declines by name
    # natively, and the VM wraps it.
    ("extern_complex_struct_bind_converts_runs",
     "extern_complex_struct_bind_converts.velo",
     ["--quiet", "--extern-schedulers", "1"], [r"^3 1$"], [], 0),
    ("extern_complex_struct_bind_converts_declines",
     "extern_complex_struct_bind_converts.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: main@\d+: a runtime=\"complex\" '@extern' struct result is "
      r"bound to a name of another type \(its read writes through the "
      r"binding's name\)"],
     [r"internal:"], 1),
    ("lang_extern_complex_native_struct_result_runs",
     "extern_complex_native_struct_result.velo",
     ["--quiet", "--extern-schedulers", "1"],
     [r"quot=3 rem=1"], [r"quot=(?!3\b)", r"rem=(?!1\b)"], 0),
    ("lang_extern_complex_native_struct_result_lowers",
     "extern_complex_native_struct_result.velo", ["--quiet", "--emit-c"],
     [r"lldiv_t velo__s;",
      # DEC-CX-4's modelled size can pass a struct declared as a leading
      # PREFIX of a bigger real C record (review Blocker), so the emitted
      # C's own _Static_assert on the REAL header type's sizeof is the
      # backstop that actually closes DEC-CX-5 — assert it is present and
      # names this real type, not just the gate's declined-above-the-cap
      # message (covered by the oversize row below).
      r"_Static_assert\(sizeof\(lldiv_t\) <= VELO_CONFIG_PAYLOAD_MAX,",
      r"velo__a->velo__ret\.velo__s = lldiv\(\(int64_t\)velo__a->velo__a0, "
      r"\(int64_t\)velo__a->velo__a1\);",
      r"sizeof velo__a->velo__ret\)\) \{",
      r"lldiv_t velo__cpxret = \{0\};",
      r"velo_future_get\(\w+, &velo__cpxret, sizeof velo__cpxret\);",
      r"velo_new_LLDivT\(velo__arena, velo__cpxret\.quot, "
      r"velo__cpxret\.rem\);"], [], 0),
    ("lang_extern_complex_native_struct_result_compiles",
     "extern_complex_native_struct_result.velo",
     ["--quiet", "--emit-c", "--check"], [], [], 0),
    # DEC-CX-5: a native struct RESULT larger than the future's inline
    # 128-byte payload cell still declines — a real, permanent boundary
    # (not "not implemented yet" the way the ARG-writeback question, Slice
    # C, is). See the fixture's own docstring for why seventeen `i64`
    # fields (136 bytes) is the smallest oversize shape rather than an
    # arbitrarily large one.
    ("lang_extern_complex_native_struct_result_oversize_declines",
     "extern_complex_native_struct_result_oversize.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: make_big@\d+: a runtime=\"complex\" '@extern' returning a "
      r"native struct larger than VELO_CONFIG_PAYLOAD_MAX \(128\) bytes "
      r"does not lower \(the VM runs it\)",
      r"error: the C backend cannot natively compile this program"],
     [], 1),
    # The boundary's OTHER edge (review nit): a struct result of EXACTLY
    # 128 bytes must still lower — nothing else in the corpus would catch
    # an accidental `>=` where the gate means `>`. Sixteen `i64` fields,
    # one fewer than the oversize fixture's seventeen.
    ("lang_extern_complex_native_struct_result_at_cap_lowers",
     "extern_complex_native_struct_result_at_cap.velo",
     ["--quiet", "--emit-c"],
     [r"Cap128 velo__s;",
      r"velo_new_Cap128\(velo__arena, velo__cpxret\.f0, velo__cpxret\.f1,"],
     [r"decline:"], 0),
    # CPLX-LOOP-ROOT: the call root inside CONTAINER bodies — while (the
    # drain-loop shape, pq's contract), Domain-body while, top-level if /
    # if-in-loop / match arm / coop while, and a range for with a
    # COMPUTED stop. One fixture per gate+emitter pairing. What actually
    # shipped is ONE KEYING PREDICATE (node_has_async_or_call): every
    # dispatch/count/gate site that asked "does this statement park" via
    # the syntactic node_has_async now also sees a call park — under the
    # old keying these bodies gate-admitted but SYNC-lowered into calls
    # to symbols that do not exist (the fence-lift probe's measured
    # broken-C class). ABSOLUTE sums throughout; each fixture docstring
    # derives its own number.
    ("lang_extern_complex_callee_loop",
     "extern_complex_callee_loop.velo",
     ["--quiet", "--extern-schedulers", "1"],
     [r"closed=3 bad=0"], [r"closed=(?!3\b)", r"bad=(?!0\b)"], 0),
    ("lang_extern_complex_callee_loop_compiles",
     "extern_complex_callee_loop.velo",
     ["--quiet", "--emit-c", "--check"],
     [], [], 0),
    ("lang_extern_complex_callee_loop_domain",
     "extern_complex_callee_loop_domain.velo",
     ["--quiet", "--extern-schedulers", "1"],
     [r"rounds=2 bad=0"], [r"rounds=(?!2\b)", r"bad=(?!0\b)"], 0),
    ("lang_extern_complex_callee_loop_domain_compiles",
     "extern_complex_callee_loop_domain.velo",
     ["--quiet", "--emit-c", "--check"],
     [], [], 0),
    ("lang_extern_complex_callee_branch",
     "extern_complex_callee_branch.velo",
     ["--quiet", "--extern-schedulers", "1"],
     [r"total=251"], [r"total=(?!251\b)"], 0),
    ("lang_extern_complex_callee_for",
     "extern_complex_callee_for.velo",
     ["--quiet", "--extern-schedulers", "1"],
     [r"closed=3"], [r"closed=(?!3\b)"], 0),
    # A call in a nested EXPRESSION position (`total + shut(f)`) binds
    # first (gitea #310), so it runs like the root.
    ("lang_extern_complex_callee_nonroot",
     "extern_complex_callee_nonroot.velo",
     ["--quiet", "--extern-schedulers", "1"],
     [r"total=0"], [r"total=(?!0\b)"], 0),
    # The FINAL-REFUSAL keying's own pin (review SF1) USED TO BE a decline
    # row here (a container whose gate REFUSES — a call root plus an
    # unthreadable break/continue buried in a `match` arm — must decline
    # rather than the emitter walking into the call, which SEGFAULTS on a
    # gate-refused loop like this one). Gitea #309 admitted exactly that
    # shape (emit_async_match now threads the loop's context into a match
    # arm, mirroring what #108 already did for a bare `return`), so this
    # fixture's break now LOWERS too — the sibling below already exercises
    # the identical node_has_async_or_call keying with a `return`, so
    # losing the negative pin here costs no coverage of that property; see
    # the fixture's own docstring for the #108 and #309 history and why no
    # replacement decline shape was substituted.
    ("lang_extern_complex_callee_gate_refused_lowers",
     "extern_complex_callee_gate_refused.velo",
     ["--quiet", "--emit-c", "--check"],
     [], [], 0),
    # THE POSITIVE TWIN (gitea #108): the SAME call-root loop, with a
    # `return` in place of the break above, now LOWERS -- the shape this
    # fixture used to pin as a decline before #108 admitted a `return`
    # inside a park loop. `--check` holds the emitted C to a real compile;
    # the RUN half needs `--extern-schedulers` (a dedicated scheduler for
    # the `runtime="complex"` externs) so it is not exercised here --
    # `extern_complex_callee_gate_refused.velo`'s own docstring records
    # that `tools/parity.sh` confirms VM/native agreement by hand.
    ("lang_extern_complex_callee_gate_refused_return_lowers",
     "extern_complex_callee_gate_refused_return.velo",
     ["--quiet", "--emit-c", "--check"],
     [], [], 0),
    # gitea #309 review / #563 S6: the `coop` twin of the call-root loop
    # with a `return`. It pinned native_coop_while_ok's #108 refusal (the
    # gate's own decline, never an emitter segfault) until #563 S6 found
    # the `return` was the walker's ordinary RETURN arm all along; it now
    # LOWERS and `--check` holds the C to a real compile (the fixture's
    # docstring records the by-hand parity run with --extern-schedulers).
    ("lang_extern_complex_callee_coop_return_lowers",
     "extern_complex_callee_coop_return_lowers.velo",
     ["--quiet", "--emit-c", "--check", "--why-not-native"],
     [], [r"decline:", r"cannot natively compile"], 0),
    # R1: a bounded Domain BOUNDS the extern park, and the deadline is
    # the ANSWER (the recv rule) — the job cannot be cancelled, so the
    # wait is ABANDONED and the block faults, on BOTH backends. The run
    # row pins the VM's named fault (~50ms fault, ~2s exit while the
    # tier joins); the lowers row's pin is the bounded registry park
    # ALONE — velo_cgdomain_expire appears in the pre-R1 emission too
    # (the shared await arm), so its presence discriminates nothing and
    # is asserted only as context; the parity block below pins
    # agreement (plant-proven: with the native arm removed, the native
    # side ran unbounded and printed the result, rc 0 vs 1 — the exact
    # pre-R1 divergence).
    # The forbidden watchdog pattern is R4's pin: this fixture's 2 s
    # sqlite3_sleep on the dedicated scheduler logged "overran slice"
    # on every run before the dedicated-id suppression existed.
    ("lang_extern_complex_deadline", "extern_complex_deadline.velo",
     ["--quiet", "--extern-schedulers", "1"],
     [r"deadline expired while awaiting runtime=\"complex\"",
      r"cannot be cancelled and is abandoned"],
     [r"overran slice"], 1),
    ("lang_extern_complex_deadline_lowers", "extern_complex_deadline.velo",
     ["--quiet", "--emit-c"],
     # \s* spans the wrap clang-format puts after the long call's paren.
     [r"velo_future_await_timeout\(\s*velo__self", r"velo_cgdomain_expire"],
     [], 0),
    ("lang_extern_complex_deadline_compiles", "extern_complex_deadline.velo",
     ["--quiet", "--emit-c", "--check"],
     [], [], 0),
    # The child-cancel edge (review Should-fix 3): the owner's deadline
    # cancels a child parked on its dispatched extern; the child's
    # teardown ABANDONS the job (vm_state_fini). This row pins the
    # BEHAVIOR (owner continues, rc 0, no hang); the leak half is
    # LSan-only — verified in-slice against build-asan/src/velo (920
    # bytes without the abandon, clean with it) and recorded, since no
    # instrumented gate runs these fixtures.
    ("lang_extern_complex_child_cancel", "extern_complex_child_cancel.velo",
     ["--quiet", "--extern-schedulers", "1"],
     [r"before", r"after"], [], 0),
    # GI bootstrap (gitea #35 slice 1): today's @extern surface reaches
    # libgirepository — a typelib loads and a namespace enumerates, with
    # ZERO language changes (handles + a None-able GError** + the
    # "girepository-1.0" alias). Version-stable assertions only: GI info
    # counts and ordering move between releases.
    ("lang_extern_gi_enumerate", "gi_enumerate.velo",
     ["--quiet"],
     [r"gi ok", r"True"], [], 0),
    # gitea #716: the same fixture RUN on the VM (the decline row that used
    # to precede this never ran it), which is how the #72 S4d flip's width bug escaped:
    # the handle (statically a STRUCT) rides the operand stack as a
    # two-slot cell, the channel movers moved one slot, and the Debug
    # kind walker aborted ("a two-slot any but the arm reads a one-slot
    # struct"); Release segfaulted. 1 + 1 = 2.
    ("lang_extern_view_chan_elem_runs", "extern_view_chan_elem.velo",
     ["--quiet"], [r"^2$"], [r"vm kinds"], 0),
    # gitea #716: an @extern handle through EVERY channel mover on the
    # VM -- send / recv, `for x in ch` (CHAN_FOR_NEXT), a select over a
    # child that received one, and a request channel whose request and
    # reply are handles (ask / the request recv / reply). Each mover's
    # width is the element's SLOT kind (compiler.c chan_slot_kind) and a
    # cell rides the envelope (velo_lang_chan_elem_rides_envelope); a
    # plant at any one site aborts the Debug walker or lane here (the
    # fixture's `x == None` NARROW reads the handle's TAG), or segfaults.
    ("lang_extern_handle_chan_movers", "extern_handle_chan_movers.velo",
     ["--quiet"], [r"^3$", r"^4$", r"^1$", r"^2$"], [r"vm kinds"], 0),
    # GI 7a — callbacks are CHANNEL SENDS: the COMPLETE live round trip.
    # GLib timeouts fire on the dedicated tier scheduler running the
    # runtime="complex" mainloop; the fixed-signature runtime stub
    # forwards each tick's discriminant through the chan HOST into a
    # bounded velo channel; the pump task recvs three (3*7=21), quits
    # the loop (thread-safe by GLib contract), and the complex call
    # completes. emit.dropped() == 0 pins the drop contract's counter.
    ("lang_gi_emit_ticks", "gi_emit_ticks.velo",
     ["--quiet", "--extern-schedulers", "1"],
     [r"^21$", r"^True$", r"^0$"], [], 0),
    # GI 7b — the same contract for a GObject SIGNAL, and headless in a
    # stronger sense than 7a's: no mainloop, no dedicated tier (NO
    # --extern-schedulers here, deliberately — g_cancellable_cancel
    # emits synchronously on the calling velo thread), and `recv` at a
    # plain task's top level.
    #
    # `^9$` is the ONE discriminating pattern and carries the whole
    # round trip — MEASURED against three neuterings, each of which
    # still exits 0 and still prints True/False/0, so the booleans alone
    # certify nothing: a bogus signal name (connect returns 0) prints
    # False/False/True/0, deleting the cancel prints True/False/False/0,
    # and flags=0 instead of G_CONNECT_SWAPPED prints True/False/True/0
    # — the stub then receives the INSTANCE as its first argument
    # instead of its envelope, which is exactly what the swapped
    # connection exists to prevent. None of the three reaches 9.
    #
    # BOTH backends: emit_cast="GCallback" supplies the cast the
    # emitter cannot infer (GObject types every handler void(*)(void);
    # 7a's g_timeout_add needed none only because GSourceFunc IS the
    # stub's type). The rt_cases sibling below carries the native leg;
    # this row is the VM's.
    ("lang_gi_signal_cancel", "gi_signal_cancel.velo", ["--quiet"],
     [r"^True$", r"^False$", r"^9$", r"^0$"], [], 0),
    # GIR7: the view's 32-bit widths against a real GLib GError
    # (GQuark domain / gint code / gchar *message) — slice 6a's residue,
    # since extern_view.velo declares only str and i8 members. This row is
    # the ABSOLUTE expectation (42 / len 4 / the domain equals the quark
    # velo asked for); the parity row below is the LAYOUT check, and it
    # needs both — parity alone cannot see a wrong answer both backends
    # agree on, and this row alone cannot see an offset model that only
    # the VM walks.
    # The GI epic's DEMO (slice 8): a GTK window on the cooperative
    # pump — all GTK on one velo thread, the tick forwarded through the
    # 7a/7b machinery, self-quitting. Self-skips without a display.
    # ^7$ is the ONE discriminating pattern (both arms print the final
    # line); the alternation lets the skip arm pass. Wall time is
    # backstopped by THIS ROW's subprocess timeout, not the pump budget
    # — a blocking iteration with no pending source waits indefinitely
    # (review-measured 16 s on a planted long clock); happy-path worst
    # case is 150 turns x ~31 ms ≈ 4.7 s. The runtime's slice watchdog
    # WARNs on the blocking turns — expected stderr for this row.
    ("lang_gtk_hello", "gtk_hello.velo", ["--quiet"],
     [r"^gtk demo ok$", r"^(no display|7)$"], [], 0),
    # GTK4-NATIVE: the same demo against GTK 4, whose dev headers this
    # box HAS — so it is the twin that carries the native leg (the
    # rt_cases parity row below), while the GTK 3 one above keeps the
    # runtime-only/dlopen posture. This row is still the VM's half, and
    # its shape is deliberately the GTK 3 row's: ^7$ is the ONE
    # discriminating pattern, since both arms print the final line and a
    # boolean row would certify only that the process ended; the
    # alternation lets the self-skip arm (gtk_init_check False on a
    # displayless box) pass. Wall time is backstopped by THIS ROW's
    # subprocess timeout, not the pump budget — a blocking iteration
    # with no pending source waits indefinitely; happy-path worst case
    # is 150 turns x ~31 ms. The runtime's slice watchdog WARNs on the
    # blocking turns — expected stderr for this row.
    ("lang_gtk4_hello", "gtk4_hello.velo", ["--quiet"],
     [r"^gtk4 demo ok$", r"^(no display|7)$"], [], 0),
    ("lang_gi_error_view", "gi_error_view.velo", ["--quiet"],
     [r"^42$", r"^4$", r"^True$"], [], 0),
    # T-CAP c (gitea #35): a counted C array binds as List[u8] via
    # array_len= — the length is auto-supplied from the list's own
    # count and never appears in the velo signature. MD5("hi") and
    # MD5("") are RFC 1321 facts, not GLib internals; the empty call
    # also exercises the codegen wrapper's OOM-fallback buffer's
    # ORDINARY (non-OOM) empty-list path, which must report length 0.
    ("lang_gi_checksum_array", "gi_checksum_array.velo", ["--quiet"],
     [r"^49f68a5c8493ec2c0bf489821c21fc3b$",
      r"^d41d8cd98f00b204e9800998ecf8427e$"], [], 0),
    # GI 7a's NATIVE half, emission-pinned: the Emit pair fans out to
    # (stub, envelope) C arguments, the host boots lazily, and main's
    # terminate finis it. GIR1 unblocked the LIVE native loop and GIR5
    # made its C compilable unaided (glib is a lib ALIAS now, and
    # --include-flags answers with BOTH of glib's dirs), so the run
    # halves are the parity rows below — emit_register and
    # gi_emit_ticks. This row keeps the EMISSION SHAPE, which parity
    # cannot see: parity compares answers, and the four patterns below
    # are how the answer is produced.
    ("lang_emit_lowers", "emit_register.velo",
     ["--quiet", "--emit-c"],
     [r"velo_chan_host_emit_stub,",
      r"velo_cgrt_emit_env\(velo__emit_ensure\(\)",
      r"static velo_chan_host_t \*velo__emit_host",
      r"velo_cgrt_emit_fini\(velo__emit_host"],
     [], 0),
    # The `pq` module's plumbing (gitea #41): a connect that CANNOT
    # succeed (port 1, 1 s cap) — deterministic on every box, with or
    # without a PostgreSQL server, and it walks the whole chain: the
    # embedded module loads, libpq dlopens through the alias,
    # PQconnectdb round-trips, the failure path FINISHES the handle
    # before returning None. The live-query surface was validated
    # in-slice against a throwaway initdb cluster (connect over a
    # scratch unix socket, TUPLES_OK, values, NULL detection,
    # FATAL_ERROR on a bad query) — a server-dependent GATE would
    # report the environment, so it is not one.
    # `False` FORBIDDEN (review SF3: the fixture's boolean prints all
    # say True on the good path, and without the forbid a planted wrong
    # expectation passed — the required `True` was satisfied by an
    # EARLIER print).
    ("lang_pq_connect_fail", "pq_connect_fail.velo",
     ["--quiet"],
     [r"connect failed as expected", r"True"], [r"False"], 0),
    # T-CAP (a): the free= axis LOWERS — the emitted extwrap copies then
    # calls the declared releaser NULL-GUARDED, mirroring the VM (the
    # call-site pattern, not a name a dead artifact carries:
    # `PQfreemem((void *)`). The run half is the row above (the
    # fixture's live escape line) + the VM unit pin under
    # asan_runtime_tier + the in-slice ASan validations (VM strdup
    # 1000x, native 502x live, GI 301x).
    ("lang_pq_free_lowers", "pq_connect_fail.velo",
     ["--quiet", "--emit-c"],
     [r"PQfreemem\(\(void \*\)"], [], 0),
    # T-CAP (b): the List[str] boundary LOWERS — the extwrap builds an
    # arena char*[] from the i64-slot list (the call-site pattern:
    # `velo__arr` built and passed).
    ("lang_pq_str_array_lowers", "pq_connect_fail.velo",
     ["--quiet", "--emit-c"],
     [r"char \*\*velo__arr", r"velo__arr\d+\[velo__a\d+->velo__len\] = NULL"],
     [], 0),
    # Row F14 (gitea #2022, DEC-DOS-15 (a)): connect_timeout ends a
    # connect to a silent listener with a timeout, and statement_timeout
    # reaches the server as options=-c statement_timeout=N in the startup
    # packet the listener reads back.
    ("lang_pq_timeouts", "pq_timeouts.velo",
     ["--quiet"],
     [r"True\nTrue\nTrue\nTrue\nTrue\nTrue\nTrue"], [r"False", r"oom"], 0),
    # ...and the three refusals, each before libpq is called: a bound of
    # 0, a conninfo that names connect_timeout itself, and
    # statement_timeout over a conninfo that names options.
    ("lang_pq_connect_timeout_zero", "pq_connect_timeout_zero.velo",
     ["--quiet"],
     [r"pq\.connect\(\): connect_timeout must be positive or None"], [], 1),
    ("lang_pq_conninfo_timeout_refused", "pq_conninfo_timeout_refused.velo",
     ["--quiet"],
     [r"pq\.connect_raw\(\): conninfo names connect_timeout"], [], 1),
    ("lang_pq_statement_timeout_options", "pq_statement_timeout_options.velo",
     ["--quiet"],
     [r"pq\.connect\(\): conninfo names options"], [], 1),
    # PQ-ASYNC: the module's async surface (send_query/get_result) on a
    # handle that CANNOT work. `_get_result` is the FIRST
    # runtime="complex" binding inside an IMPORTED stdlib module, so
    # this is also the first proof the meta kwarg survives the loader's
    # merge (which keeps a module's DECLARATIONS, not the module).
    # ABSOLUTE values, not "ok": measured on a CONNECTION_BAD handle,
    # PQsendQuery returns 0 and PQgetResult returns NULL immediately, so
    # the documented drain loop terminates at 0 iterations.
    ("lang_pq_async_fail", "pq_async_fail.velo",
     ["--quiet", "--extern-schedulers", "1"],
     [r"status=1", r"sent=False", r"drained=0", r"again_none=True"],
     [r"sent=True", r"drained=[1-9]", r"again_none=False", r"oom"], 0),
    # ...and THE DISCRIMINATING HALF. Everything the row above prints, a
    # merge that DROPPED the runtime="complex" kwarg would print too —
    # it would just run PQgetResult inline on the scheduler thread. Only
    # the tier REQUIREMENT proves the kwarg crossed the merge, so run
    # the same fixture without --extern-schedulers and demand the
    # refusal (the lang_extern_complex_requires_tier shape, through an
    # import this time).
    ("lang_pq_async_requires_tier", "pq_async_fail.velo",
     ["--quiet"],
     [r"runtime=\"complex\" 'PQgetResult'",
      r"no dedicated scheduler is free", r"--extern-schedulers"],
     [r"drained="], 1),
    # THE DECLINE ROW THAT USED TO SIT HERE DID ITS JOB AND RETIRED.
    # lang_pq_async_declines_natively pinned "an async-callee call
    # outside the admitted root position" — the drain loop — and its
    # comment promised that when the loop-position widening landed it
    # would go red and point at wiring the native leg. CPLX-LOOP-ROOT
    # landed it: the fixture now LOWERS whole (the drain loop included),
    # so the pin flipped exactly as designed and pq_async_fail.velo sits
    # in rt_cases beside pq_connect_fail.velo — compiled, run, and
    # diffed against the VM. The two handle-regression forbids the row
    # carried moved with it: the loop fixture rows above pin the
    # container positions, and the native_ret/native_arg decline rows
    # keep the handle narrowing's teeth.

    # R3: the CHECKER refuses a complex extern call where there is no
    # task to park — a generator body and a dunder body — making the
    # refusal a compile error with a source position on BOTH backends;
    # the VM's pre-dispatch no_park fence stays as the belt for the
    # indirect routes the checker cannot see.
    ("lang_extern_complex_in_generator", "extern_complex_in_generator.velo",
     ["--quiet"],
     [r"cannot be called in a generator body"], [], 1),
    ("lang_extern_complex_in_dunder", "extern_complex_in_dunder.velo",
     ["--quiet"],
     [r"cannot be called in a '__str__' dunder"], [], 1),
    # --why-not-native: the gates SAY why they refused. The trace must name the
    # DECLARATION and the RULE, because "cannot natively compile this program"
    # names neither — learning it used to mean instrumenting a throwaway copy of
    # the tree with fprintf and bisecting. Read bottom-up: the innermost rule
    # first, then each enclosing scope reporting the same refusal as it unwinds.
    ("why_not_native_traces_the_rule", "why_not_native.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     # `@\d+` asserts the SOURCE LINE field is there: naming the declaration
     # without saying where it is was measured as the remaining gap after the
     # first pass, so the line is part of the contract, not decoration.
     # `main`, not the Domain's `as d`: the name is the DECLARATION that failed
     # to lower. This row used to expect `d@` — a `with ... as d` alias printed
     # as though it were a declaration, which is the wrong-name class the
     # decline machinery now refuses to produce.
     [r"decline: main@\d+: a statement in the Domain body does not lower",
      r"decline: main@\d+: this statement does not lower natively",
      r"decline: main@\d+: a body statement does not lower",
      r"decline: main@\d+: task does not lower",
      r"error: the C backend cannot natively compile this program"], [], 1),
    # The await-bind decline names the RESULT's boundary rule whether or not
    # the bind is annotated: since gitea #715 (#546 G6) an unannotated bind
    # (`r = await h`) is typed by the checker's recorded await type, so a
    # crossing result LOWERS (the codegen `await_unannotated_*` cases) and a
    # non-crossing one gets the same honest boundary message as its
    # annotated twin. The old "binding is unannotated" advice is gone (the
    # type was never unknown); the negatives are the teeth on both rows.
    ("why_not_native_await_unannotated", "await_unannotated_bind.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: main@\d+: this `await` result type does not cross"],
     [r"binding is unannotated"], 1),
    ("why_not_native_await_boundary_kept", "await_noncrossing_annotated.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: main@\d+: this `await` result type does not cross"],
     [r"binding is unannotated"], 1),
    # gitea #714 (#546 DEC-546-3 (a)): a range await result's cell SHARES
    # (what the VM does), so native declines it in the E5 arm by CAPABILITY
    # -- exit 1 with the funnel text. Were it still a REFUSE cell, the gate
    # would take the checker belt (gitea #713) and a Debug build would abort
    # (134); the negative names the belt's text.
    ("why_not_native_await_range_capability", "await_range_result.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: main@\d+: this `await` result type does not cross"],
     [r"checker: a spawned result's REFUSE cell"], 1),
    # gitea #85 pin (g): the region-slot escape gate's interprocedural
    # recursion (callee_param_safe, codegen_gate_escape.c) is bounded by
    # VELO_CG_ESCAPE_GATE_MAX_DEPTH, and hitting it must be LOUD (a named
    # CG_DECLINE, never a silent `return false`) — this fixture is a 40-hop
    # forwarding chain, comfortably past the cap. UNLIKE every other row in
    # this family, expect_rc is 0: the cap only declines the region-SLOT
    # optimisation for the one binding on this path (the pool fallback takes
    # over, exactly as any other declined binding), never the whole
    # program's native compile — the negative asserts exactly that this
    # stays a slot-only decline. See region_slot_escape_depth_cap's own
    # docstring for the exact hop arithmetic.
    ("why_not_native_escape_gate_depth_cap",
     "region_slot_escape_depth_cap.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: f\d+@\d+: region-slot escape recursion exceeds "
      r"VELO_CG_ESCAPE_GATE_MAX_DEPTH"],
     [r"error: the C backend cannot natively compile this program"], 0),
    # --why-not-rewind (gitea #228 S1, DEC-SP-8): the scoped-pool escape
    # predicate's verdict per scope, the --why-not-native pattern. The trace
    # must name the declaration (a method as Owner.method), the loop's line,
    # the scope kind and, for a refusal, the RULE ID and where it fired. The
    # negative pins that the eligible string loop is not reported refused and
    # that the depth cap is never a silent admission of the chained loop. A
    # report, not a gate: exit 0.
    ("why_not_rewind_traces_each_scope", "why_not_rewind.velo",
     ["--quiet", "--why-not-rewind"],
     [r"scope: Tally\.spin@\d+ while iteration: eligible",
      r"scope: main@174 while iteration: eligible",
      r"scope: main@178 while iteration: escape: outer-mutation at "
      r"main@179: ",
      r"scope: main@181 for iteration: escape: lazy-pull at main@181",
      r"scope: main@181 for instance: eligible",
      r"scope: main@183 while iteration: escape: callee-depth at f\d+@\d+"],
     [r"main@174 while iteration: escape",
      r"main@183 while iteration: eligible"], 0),
    # gitea #1855: the loop is judged on the tree the native backend lowers
    # (pruned, nested-call hoisted), so a `!` the hoist rewrites into a store
    # on the outer struct is an escape here as it is in the exit plan; the
    # loop beside it that keeps nothing stays eligible.
    ("why_not_rewind_hoisted_loop", "why_hoisted_loop.velo",
     ["--quiet", "--why-not-rewind"],
     [r"^scope: main@36 while iteration: escape: outer-mutation at "
      r"step@28: ",
      r"^scope: main@43 while iteration: eligible$"],
     [r"main@36 while iteration: eligible"], 0),
    # --why-pinned (gitea #447 S1/S2): the spawn-site placement
    # classification's verdict per site, the --why-not-rewind pattern. The
    # trace must name the declaration (a method as Owner.method), the spawn's
    # line, and for a pinned site the RULE ID; the parallel for's synthesized
    # spawn reports at the loop's own line as remote-safe. S2's rule: the two
    # scalar-argument spawns (in a method, in a task) are parking children
    # and remote-safe. S3's (gitea #447): the Chan-argument spawn whose child
    # only SENDS is remote-safe too (the ring is cross-core), while the one
    # whose callee RECEIVES from a channel is pinned `body-chan-recv`; the
    # retired `arg-chan`/`body-chan` ids never appear. The negatives pin that
    # a pinned site is not reported remote-safe and vice versa. A report, not
    # a gate: exit 0.
    ("why_pinned_traces_each_spawn", "why_pinned.velo",
     ["--quiet", "--why-pinned"],
     [r"^spawn: Runner\.go@21: remote-safe \(parking child\)$",
      r"^spawn: main@41: remote-safe \(parking child\)$",
      r"^spawn: main@44: remote-safe \(parking child\)$",
      r"^spawn: main@46: pinned: body-chan-recv: ",
      r"^spawn: main@48: remote-safe \(parallel for child\)$"],
     [r"main@41: pinned", r"main@44: pinned", r"main@46: remote",
      r"main@48: pinned", r"Runner\.go@21: pinned", r"arg-chan",
      r"pinned: body-chan: "],
     0),
    # gitea #1210: a task whose recursion over a slice reads by offset runs
    # in a minted worker; both reports key its rows by the task the source
    # wrote, once (the forwarding body's own call row is not reported).
    ("why_pinned_names_the_slice_task", "why_slice_worker.velo",
     ["--quiet", "--why-pinned"],
     [r"^spawn: total@16: remote-safe \(parking child\)$"],
     [r"___I___"],
     0),
    ("why_not_rewind_names_the_slice_task", "why_slice_worker.velo",
     ["--quiet", "--why-not-rewind"],
     [r"^call: total@11: "],
     [r"___I___", r"call: total@11: [^\n]*\ncall: total@11: "],
     0),
    # gitea #1211: another module's `-> str` task named like a builtin proves
    # nothing about the builtin call: the base is reported as a return.
    ("acc_rec_other_module_task_proves_nothing", "acc_ord_main.velo",
     ["--quiet"],
     [r"acc_ord_main\.velo:12:9: error: returning int from a task declared "
      r"to return str"],
     [r"cannot mix"], 1),
    # gitea #1211: the accumulator rewrite's worker loop, and a tail loop
    # whose str parameter only grows, each append in place and rewind; a
    # parameter rebound per pass would keep every pass (quadratic memory).
    ("why_not_rewind_str_accumulators", "why_acc_worker.velo",
     ["--quiet", "--why-not-rewind"],
     [r"^scope: digits@7 while iteration: eligible$",
      r"^scope: stars@14 while iteration: eligible$"],
     [r"___I___", r"escape:", r"carry:"],
     0),
    # gitea #207 S2: a protocol spawn is placed by the satisfiers the program
    # can REACH (prune.h's set). pinreach_mod's `Teller` satisfies H and
    # holds a Chan but is never constructed; before the reachability rule
    # it pinned this site arg-chan (a field of the parameter's possible
    # satisfier is a `Chan`), the way an imported
    # channel-holding `http` Handler would pin every server's connections.
    ("why_pinned_unreachable_satisfier", "why_pinned_reach.velo",
     ["--quiet", "--why-pinned"],
     [r"^spawn: main@30: remote-safe \(parking child\)$"],
     [r"pinned"],
     0),
    # --dump-cancel-plan (gitea #154 S1, DEC-DC-6 (a)): the shared cancel
    # plan, one line per park point — position, kind, the explicit
    # (defer_top/scope_depth/joining_scope) triple, then the ordered chain.
    # Pins the four orderings a reader most needs: a sync call's callee
    # joined BEFORE the caller's errdefer/defer (§4.1), a park in a Domain
    # running the block defer, THEN the join, then the task defer (§5 rule
    # 2), the fall-through drain-join naming the join and the task defer
    # only (no double run, §4.3) and a coop yield after the loop's pass.
    # The negatives pin that the drain-join never lists the block defer
    # again and that the program is not RUN. A report, not a gate: exit 0.
    ("dump_cancel_plan_traces_each_park", "dump_cancel_plan.velo",
     ["--quiet", "--dump-cancel-plan"],
     [r"^cancel-plan: kid@12: 1 park$",
      r"^park: work@24:14 call 'kid' \[2/0/-\]: call-join 'kid'@24, "
      r"errdefer@22, defer@20$",
      r"^park: main@38:13 await \[2/1/-\]: defer@35, join d@34, defer@32$",
      r"^park: main@34:5 scope-join \[1/1/0\]: join d@34, defer@32$",
      r"^park: main@44:28 coop-yield \[1/0/-\]: defer@32$"],
     [r"scope-join .*defer@35", r"work done", r"main done"], 0),
    # --dump-exit-plan (gitea #563 S0): the shared exit plan, one line per
    # escape -- position, kind, then the ordered obligations. Pins the
    # orderings the plan exists for: a return out of a Domain runs the block
    # defer, THEN the join, then the task defer; the fall-through runs the
    # block defer then its join only; a labelled break runs only the pass's
    # defer and that loop's rewind; a `!` edge runs the errdefer, a plain
    # return does not. Negatives: the program is not RUN, and no non-error
    # edge lists the errdefer.
    ("dump_exit_plan_traces_each_escape", "dump_exit_plan.velo",
     ["--quiet", "--dump-exit-plan"],
     [r"^exit-plan: main@34: 4 exits$",
      r"^exit: main@48:13 return: defer@39, join d@38, defer@36$",
      r"^exit: main@38:5 fall-through: defer@39, join d@38$",
      r"^exit: main@46:17 break 'outer': defer@43, rewind@42$",
      r"^exit: work@30:22 propagate error: errdefer@28$",
      r"^exit: work@31:5 return: none$"],
     [r"return: .*errdefer", r"^task$", r"^block$"], 0),
    # --dump-bytecode (gitea #563 S0, DEC-563-8): the VM listing a later
    # slice diffs to prove byte identity. Pins the format's anchors -- a
    # chunk header with its counts, a constant, an interned string, a
    # position row, an instruction with and without an operand -- and that
    # nothing RUNS.
    ("dump_bytecode_lists_each_chunk", "dump_exit_plan.velo",
     ["--quiet", "--dump-bytecode"],
     [r"^chunk kid@13: 7 instrs, 1 consts, 0 strs$",
      r"^chunk work@26: \d+ instrs, \d+ consts, \d+ strs$",
      r"^  str 0: \"undo\"$",
      r"^  local 0: n kind int$",
      r"^  const 0: int 1$",
      r"^  @15:5 \S*dump_exit_plan\.velo$",
      r"^  0000 SCOPE_MARK 0$",
      r"^  0001 CONST 0$",
      r"^  0002 SLEEP$",
      r"^  \d{4} DOMAIN_JOIN$"],
     [r"^task$", r"^block$", r"0x[0-9a-f]{6,}"], 0),
    # --dump-fault-plan (gitea #563 S5 = #544 S2): THE POSITION RULE as a
    # plan table both backends read. Pins a head row (an `if` condition
    # blames its statement's start, not its own column), a nested
    # statement's own row, the `for` iterable's and the `if n_is_big(5)`
    # head's rows, and that nothing RUNS. Negative: no head row blames
    # anything but its own statement's start (the back-reference).
    ("dump_fault_plan_blames_each_head", "dump_exit_plan.velo",
     ["--quiet", "--dump-fault-plan"],
     [r"^fault-plan: check@19: 4 sites$",
      r"^site: check@21:8 head of 21:5: 21:5$",
      r"^site: check@22:9 stmt: 22:9$",
      r"^site: main@42:18 head of 42:9: 42:9$",
      r"^site: main@47:12 head of 47:9: 47:9$"],
     [r"^task$", r"^block$", r"head of (\d+:\d+): (?!\1$)"], 0),
    # --dump-extern-plan (gitea #569 S2): THE RECORDED @extern PLAN both
    # backends marshal from. Pins a counted buffer's two C slots for one
    # velo argument (the auto-supplied length consumes none), an Out[i32]
    # slot that consumes no argument, a transparent struct by pointer and by
    # value, and that nothing RUNS.
    ("dump_extern_plan_lists_each_slot", "dump_extern_plan.velo",
     ["--quiet", "--dump-extern-plan"],
     [r"^extern-plan: buf@16: c-arity 3 velo-arity 2 runtime inline$",
      r"^  slot 1: List\[u8\] param 1 arg 1$",
      r"^  slot 2: array_len param 1$",
      r"^extern-plan: fill@19: c-arity 2 velo-arity 1 runtime inline$",
      r"^  slot 0: struct\* param 0 arg 0 \(P\)$",
      r"^  slot 1: handle param 1 out i32$",
      r"^  ret: struct \(P\)$"],
     [r"^ran", r"array_len param 1 arg"], 0),
    # --dump-capture-plan (gitea #567 S0): THE CAPTURE SET as a plan table
    # both backends read. Pins gitea #341's class: a name bound by a nested
    # lambda's PARAMETER (q, also main's local) is no capture of the outer
    # lambda, a comprehension's loop variable (e, also main's local) is no
    # capture while its iterable and `base` are, first-appearance order,
    # and that nothing RUNS. Negative: no set names q or e.
    ("dump_capture_plan_threads_the_binders", "dump_capture_plan.velo",
     ["--quiet", "--dump-capture-plan"],
     [r"^capture-plan: main@15: 3 lambdas$",
      r"^lambda: main@21:27 \[0\]$",
      r"^lambda: main@21:43 \[0\]$",
      r"^lambda: main@22:29 \[2\]: ys:List\[int\], base:int$"],
     [r"^ran", r"\bq:int", r"\be:int"], 0),
    # --dump-gen-plan (gitea #568 S1): the shared generator plan -- each
    # resume point and what is live across it, each lazily-pulled
    # instance's storage per backend. Pins a range cursor, a delegation's
    # handle (an arena cell natively) beside a local live only because an
    # armed defer reads it, the consumer's stack instance, and that nothing
    # RUNS (`^close ` with the space: the defer's own print; S4's `close:`
    # rows are the plan's -- gitea #568 S4: each point's CLOSE row, the
    # inner instance first, then the armed defer). Negative: no point
    # lists the rebound loop variable `i`.
    ("dump_gen_plan_lists_each_resume_point", "dump_gen_plan.velo",
     ["--quiet", "--dump-gen-plan"],
     [r"^gen-plan: inner@10: 1 resume point, 0 sites$",
      r"^resume: inner@13:9 #1: cursor@12$",
      r"^resume: outer@20:5 #1: tag, handle@20$",
      r"^resume: outer@22:5 #2: tag$",
      r"^site: outer@20:5 inner: vm heap, native arena$",
      r"^site: main@26:5 outer: vm heap, native stack$",
      r"^close: outer@20:5 #1: inner@20, defer@18$",
      r"^close: outer@22:5 #2: defer@18$"],
     [r"^ran", r"^close ", r"#\d+: .*\bi\b"], 0),
    # gitea #568 S4 (soundness review S1/S2): the abandonment rule
    # (velo_lang_gen_owes_close) is REACHABILITY over the delegation graph.
    # A 65-level chain arming no defer once tripped the Debug plan assert
    # (a depth cap answered "owes" for the head only); a 30-level fan-out-2
    # DAG once took ~2^30 walks (the timeout is the teeth).
    ("gen_close_rule_chain_past_64", "gen_close_chain65.velo", ["--quiet"],
     [r"^c 0$"], [r"Assertion"], 0),
    ("gen_close_rule_dag_is_linear", "gen_close_dag30.velo", ["--quiet"],
     [r"^c 7$"], [], 0),
    # gitea #890: the native gate walks each generator of that DAG once per
    # pull site (it walked every path: ~2^30 on Debug); the timeout is the
    # teeth, and the step function shows the generator lowered.
    ("gen_close_dag_gate_is_linear", "gen_close_dag30.velo",
     ["--quiet", "--emit-c"], [r"velo_gen_g29___I___step"], [], 0),
    ("gen_close_cycle_gate_is_linear", "gen_close_cycle30.velo",
     ["--quiet", "--emit-c"], [r"velo_gen_g29___I___step"], [], 0),
    ("gen_close_cycle30_runs", "gen_close_cycle30.velo", ["--quiet"],
     [r"^c 7$"], [], 0),
    # gitea #843: the copy admission keys its cycle guard on the
    # instantiation, so without its walked list it enumerates every simple
    # path over the instantiations (factorial; the timeout is the teeth).
    ("copy_gate_complete_insts_is_linear", "copy_gate_complete_insts.velo",
     ["--quiet", "--emit-c"], [r"velo_cguser_R___G___int___I___copy___I___rec"], [], 0),
    ("copy_gate_mutual_insts_is_linear", "copy_gate_mutual_insts.velo",
     ["--quiet", "--emit-c"], [r"velo_cguser_M1___G___int___I___copy___I___rec"], [], 0),
    # THE XG3 FUNNEL-SPLIT PINS: the census's ?-class shapes now name
    # their own rules. Held-range iteration names the held-vs-call
    # distinction; a non-crossing spawn argument names the boundary at
    # the ARGUMENT's line (it was a bare false — indistinguishable from
    # every other Domain refusal). Negatives pin that the generic
    # messages no longer swallow them.
    ("why_not_native_held_range", "held_range_iterable.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: main@\d+: iterating a HELD range value does not lower"],
     [r"this for-loop's iterable does not lower"], 1),
    # No negative here: the ENCLOSING `with` legitimately relays through
    # the block-level generic in main's body, so forbidding that string
    # would pin an absence that never held (measured). The positive — the
    # named message at the ARGUMENT's line — is the pin.
    # RETIRED by the lowering-gaps epic's LG-S2 (2026-09-07): this fixture
    # (still `for_iterable_no_native_elem.velo`, name kept for history) was
    # the XG3 backstop's one reachable pin — a `List[<protocol>]` STRUCT FIELD
    # iterated in a method, which used to decline because the field's element
    # type had no native slot form. ct_slot_storable now admits a sum/
    # protocol element (the arena velo_cgproto cell), so `struct_fields_native`
    # admits the field, and this exact shape LOWERS — precisely the fallout
    # `docs/lowering-gaps-design.md` §3.1 predicted ("a List[Shape] STRUCT
    # FIELD ... falls out; pinned in S5"). It still prints 13 on both
    # backends now (see native_protocol_list_struct_field in codegen.velo,
    # the differential pin that replaces this decline assertion — a system-
    # test pattern match cannot RUN the emitted C the way assert_codegen
    # does). The XG3 backstop itself is untouched and still fires for a
    # genuinely non-native field element (e.g. a boxed CT_FUNC list); no
    # fixture pins that reachability today, which is the residue this note
    # records rather than leaves silent.
    # COOP-DICT gave this rule a NAME. Before, a coop for with a
    # non-name iterable fell into the generic funnel, so --why-not-native
    # could not distinguish "this iterable is a literal" from "this element
    # type has no native form" — two unrelated reasons with one message.
    # The positive control lives in codegen.velo (coop_for_dict_keys_native):
    # the same dict, bound to a NAME, lowers.
    # gitea #444: a literal/call iterable LOWERS now (evaluated once into a
    # persisted field — codegen.velo's park_for_hoist_* cases); a lazy
    # generator pull is the coop for's remaining NAMED non-name refusal (a
    # non-name iterable that does not itself lower still takes the generic arm).
    # gitea #1742: a coop loop yields on TIME as well as on ticks. Eighty
    # iterations of a few ms each ran in one slice (306 ms measured, the
    # watchdog warning) when only ticks counted; the forbidden pattern is
    # the pin, the checksum the context.
    ("lang_coop_heavy_body_yields_on_time", "coop_heavy_body.velo",
     ["--quiet", "--cores", "1"], [r"^604181$"], [r"overran slice"], 0),
    # gitea #1719: the watchdog warns only when the long slice kept another
    # task ready on its scheduler. A lone task's long slice is counted, not
    # printed; two tasks on one scheduler still warn (the second row is the
    # positive control: only the first discriminates the fix).
    ("lang_watchdog_alone_is_silent", "watchdog_alone.velo",
     ["--quiet", "--cores", "1"], [r"^150$"], [r"overran slice"], 0),
    ("lang_watchdog_contended_warns", "watchdog_contended.velo",
     ["--quiet", "--cores", "1"], [r"^300$", r"overran slice"], [], 0),
    ("why_not_native_coop_for_lazy_gen", "coop_for_lazy_gen_declines.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: main@\d+: a `coop for` over a lazy generator does not "
      r"lower natively",
      r"error: the C backend cannot natively compile this program"], [], 1),
    # gitea #568 S3 (DEC-568-6): every arm of the generator gates names its
    # refusal. Each row pins the arm (scoped to the GENERATOR's declaration
    # where the generator's body refused) and the lazy pull's relay at the
    # consumer; the gen-probes p04 / p12 / p19 / p28 (and p25, below).
    # p04's own `t += f(x)!` lowers since gitea #655: its row keeps the
    # consumer-body arm with a body that prints a range instead.
    ("why_not_native_gen_consumer_body", "gen_decline_consumer_body.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: work@29: the consumer body of this lazy generator pull "
      r"does not lower natively"],
     [r"decline: g@"], 1),
    ("why_not_native_gen_yield_in_with", "gen_decline_yield_in_with.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: g@9: a yield inside this statement has no generator step "
      r"arm",
      r"decline: work@17: the generator this lazy pull drives does not "
      r"lower"], [], 1),
    # p25 was a VM-only program and a named decline (S3) until DEC-568-10
    # (a) (gitea #568 S8): a yield inside a defer body is a PARSE error, at
    # the yield, on both run modes; nothing reaches a gate.
    ("gen_yield_in_defer_is_a_parse_error", "gen_yield_in_defer.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"gen_yield_in_defer\.velo:7:9: error: 'yield' inside a defer body "
      r"is not supported"],
     [r"decline:"], 1),
    # gitea #636: a lazy pull whose consumer body parks (F9) LOWERS (it
    # declined, named, from #568 S3 until #636) -- no decline is printed and
    # the C compiles.
    ("why_not_native_gen_consumer_parks", "gen_consumer_parks_lowers.velo",
     ["--quiet", "--emit-c", "--check", "--why-not-native"],
     [], [r"decline:", r"cannot natively compile"], 0),
    # gitea #1646: a FALLIBLE parking lazy pull inside a `with Domain()`
    # lowers: its `!`'s propagate path, drain-join included, sits above the
    # loop, in the plan's resume order. No decline, no internal error, and
    # the C compiles.
    ("why_not_native_gen_fallible_pull_in_domain",
     "gen_fallible_pull_in_domain_lowers.velo",
     ["--quiet", "--emit-c", "--check", "--why-not-native"],
     [], [r"decline:", r"cannot natively compile", r"internal:"], 0),
    # The Blocker COOP-DICT's review caught: the widening made the coop
    # walker's "never inspects items" assumption unsafe, silently dropping the
    # VALUE bind of `for k, v in d` (native 5 vs VM 8). It must DECLINE.
    ("why_not_native_coop_for_multi_target",
     "coop_for_multi_target_declines.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: main@\d+: a `coop for` cannot bind two targets",
      r"error: the C backend cannot natively compile this program"], [], 1),
    # gitea #563 S6: a `return` inside a `coop` loop LOWERS (it declined,
    # named, from #108 until S6) -- no decline is printed and the C compiles.
    ("why_not_native_coop_while_return", "coop_while_return_lowers.velo",
     ["--quiet", "--emit-c", "--check", "--why-not-native"],
     [], [r"decline:", r"cannot natively compile"], 0),
    # gitea #394 / #563 S6: a labelled break/continue leaving a PARK-FREE
    # loop whose head is not resumable (a lazy generator pull) LOWERS: the
    # loop lowers sync and the jump is a goto into the walker's loop -- in
    # an async loop and in a generator body. Never the hard "named
    # break/continue target does not resolve" error #394 was.
    ("why_not_native_label_escape_async_gen_for",
     "label_escape_async_gen_for_lowers.velo",
     ["--quiet", "--emit-c", "--check", "--why-not-native"],
     [], [r"decline:", r"cannot natively compile",
          r"does not resolve to an enclosing loop"], 0),
    ("why_not_native_label_escape_generator_body",
     "label_escape_generator_body_lowers.velo",
     ["--quiet", "--emit-c", "--check", "--why-not-native"],
     [], [r"decline:", r"cannot natively compile",
          r"does not resolve to an enclosing loop"], 0),
    # The sub-shape that still DECLINES (gitea #563 S6): the same jump
    # from a sync-lowered loop inside a `with Domain()` to a loop outside
    # it owes the Domain's join, a park the sync lowering cannot host. The
    # decline reads the exit plan's JOIN; the rule text is the pin.
    ("why_not_native_label_escape_domain_join",
     "label_escape_domain_join_declines.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: main@\d+: the exit plan has a labelled break/continue "
      r"leaving this sync-lowered statement and a `with Domain\(\)`",
      r"error: the C backend cannot natively compile this program"],
     [r"does not resolve to an enclosing loop"], 1),
    # gitea #603: the top-level `||` chain (codegen_native.c) tries the
    # park-loop gate on every `for`; it printed a PHANTOM "labelled
    # break/continue leaving this park-free `for`" decline for a program
    # with no labelled jump that then lowered. No decline line at all.
    ("why_not_native_for_no_phantom", "why_not_native_for_no_phantom.velo",
     ["--quiet", "--emit-c", "--check", "--why-not-native"],
     [], [r"decline:", r"cannot natively compile"], 0),
    # gitea #794: `return await h` / `return 1 + await h` in a Domain body.
    # The gate admitted any `return`; the emitter has no lowering for an
    # await in a return value and failed with "an await outside an admitted
    # position". The park hoist now binds the await first, so both lower
    # (gitea #1304); an await it cannot bind (one in a ternary arm) is still
    # a NAMED decline. The old emitter message must never appear again (the
    # teeth are the NEGATIVE, as for the #130 rows).
    ("why_not_native_return_await", "why_not_native_return_await.velo",
     ["--quiet", "--emit-c", "--why-not-native"], [],
     [r"decline:", r"cannot natively compile",
      r"an await outside an admitted position"], 0),
    ("why_not_native_return_await_expr",
     "why_not_native_return_await_expr.velo",
     ["--quiet", "--emit-c", "--why-not-native"], [],
     [r"decline:", r"cannot natively compile",
      r"an await outside an admitted position"], 0),
    ("why_not_native_return_await_arm",
     "why_not_native_return_await_arm.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: arm@\d+: an await in a return value does not lower",
      r"error: the C backend cannot natively compile this program"],
     [r"an await outside an admitted position"], 1),
    # gitea #833: the same arm, for every other value the walker has no hoist
    # for. The teeth are again the NEGATIVES: each emitter message below is
    # what the shape failed with while the arm asked nothing of the value.
    # The park hoist makes the recv comprehension its own loop (gitea #1800),
    # so this one lowers.
    ("why_not_native_return_recv", "why_not_native_return_recv.velo",
     ["--quiet", "--emit-c", "--check", "--why-not-native"], [],
     [r"decline:", r"cannot natively compile",
      r"reached the synchronous expression lowerer"], 0),
    ("why_not_native_return_park_expr", "why_not_native_return_park_expr.velo",
     ["--quiet", "--emit-c", "--check", "--why-not-native"], [],
     [r"decline:", r"cannot natively compile", r"out of the plan's order"],
     0),
    # The park hoist builds the comprehension into a temp first (gitea
    # #1278), so this one lowers; the old emitter message must never appear.
    ("why_not_native_return_comp_index",
     "why_not_native_return_comp_index.velo",
     ["--quiet", "--emit-c", "--why-not-native"], [],
     [r"decline:", r"cannot natively compile",
      r"a comprehension outside an admitted position"], 0),
    ("why_not_native_return_send", "why_not_native_return_send.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: give@\d+: a `return` value in a Domain body does not lower",
      r"error: the C backend cannot natively compile this program"],
     [r"out of the plan's order"], 1),
    ("why_not_native_return_print", "why_not_native_return_print.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: say@\d+: a `return` value in a Domain body does not lower",
      r"error: the C backend cannot natively compile this program"],
     [], 1),
    ("domain_return_close_lowers", "domain_return_close.velo",
     ["--quiet", "--emit-c", "--check", "--why-not-native"],
     [], [r"decline:", r"cannot natively compile"], 0),
    ("domain_return_park_expr_hoists", "domain_return_park_expr_hoists.velo",
     ["--quiet", "--emit-c", "--check", "--why-not-native"],
     [], [r"decline:", r"cannot natively compile"], 0),
    ("why_not_native_spawn_arg_boundary", "spawn_arg_nested_container.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: main@\d+: this spawn argument does not cross the task "
      r"boundary"],
     [], 1),
    # gitea #567 S2 / #617: the function-value declines are NAMED. FX3
    # (gitea #984): a lambda forwarding to a parking task (p30) and a parking
    # task read as a value lower natively; a parking lambda whose body does
    # more than forward still declines, in the lambda's own words (not "the
    # callee has no plain symbol"); a call through a value whose argument
    # needs a conversion (a struct into a sum parameter) names the position
    # rule.
    ("why_not_native_fnval_lambda_parks", "fnval_lambda_parks.velo",
     ["--quiet", "--emit-c", "--check", "--why-not-native"],
     [], [r"decline:", r"cannot natively compile"], 0),
    ("why_not_native_fnval_lambda_parks_body", "fnval_lambda_parks_body.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: main@\d+: a lambda body calls a task that lowers only as a "
      r"state-machine run_fn \(a parking callee\): a lambda whose body can "
      r"wait lowers natively only as one call of a task taking each of its "
      r"parameters once, as a bare name"],
     [r"the callee has no plain symbol"], 1),
    # gitea #1871: a lambda forwarding to a parking METHOD is not a forward
    # (the arm spawns a task) and says so, not "the method has no plain
    # symbol".
    ("why_not_native_fnval_lambda_parks_method",
     "fnval_lambda_parks_method.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: main@\d+: a lambda body calls a method that lowers only as "
      r"a state-machine run_fn \(a parking method\): a lambda whose body can "
      r"wait lowers natively only as one call of a task taking each of its "
      r"parameters once, as a bare name, and a method call is not such a "
      r"forward"],
     [r"the method has no plain symbol"], 1),
    ("why_not_native_fnval_lambda_parks_protocol",
     "fnval_lambda_parks_protocol.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: main@\d+: a lambda body calls a protocol method that parks: "
      r"a lambda whose body can wait lowers natively only as one call of a "
      r"task taking each of its parameters once, as a bare name, and a "
      r"method call is not such a forward"],
     [r"sits where only a plain call can reach it"], 1),
    ("why_not_native_proto_parks_return", "proto_parks_return.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: forward@\d+: a call of a protocol method that parks sits "
      r"where only a plain call can reach it \(a position the async-call "
      r"root gates refuse, e\.g\. `return c\.run\(\)`\), and a parking "
      r"implementation has no plain symbol"],
     [r"does not dispatch natively yet"], 1),
    ("why_not_native_fnval_call_conversion", "fnval_call_conversion.velo",
     ["--quiet", "--emit-c", "--why-not-native"], [], [r"decline:"], 0),
    # DEC-ND-6, the await / select edges: a refusable protocol result keeps
    # its decline where the read has no refusal path, each by its own rule.
    ("why_not_native_refusal_await_sync_called",
     "refusal_await_sync_called.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: make@\d+: sync-call-to-async: this sum/protocol result "
      r"does not cross the await"],
     [], 1),
    ("why_not_native_refusal_await_fault_view",
     "refusal_await_fault_view.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: main@\d+: an `await h ! TaskFault` view of a protocol "
      r"result the child's copy may refuse"],
     [], 1),
    ("why_not_native_refusal_select_fault_view",
     "refusal_select_fault_view.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: main@\d+: a `case r = await h ! TaskFault` view of a "
      r"protocol result the child's copy may refuse"],
     [], 1),
    ("why_not_native_fnval_parking_task_value", "fnval_parking_value.velo",
     ["--quiet", "--emit-c", "--check", "--why-not-native"],
     [], [r"decline:", r"cannot natively compile"], 0),
    # LG-S2/DEC-LG-8, review-required: the two boundary named-declines this
    # slice added had no message pin (a decline that fires but whose NAME
    # nothing checks is exactly the gate/emitter drift class CLAUDE.md warns
    # about — a review planted-and-removed both CG_DECLINE blocks and the
    # suite stayed green). Negative pins that the generic funnel/gate message
    # no longer swallows this cause.
    # RETIRED their LIST half, REPOINTED at DICT (2026-09-07, LG-S6): a
    # List[<sum type>] now has a crossing form (velo_cglist_proto_dup, routed
    # through container_dup_fn) and lowers — pinned as a POSITIVE differential
    # instead (native_sum_list_spawn_arg / native_sum_list_await_result in
    # tests/lang_cases/codegen/). REPOINTED AGAIN at the STRUCT-KEYED dict
    # (gitea #564): a str- / int-keyed Dict[K, <sum>] now lowers too
    # (velo_cgdict_{si,ii}_proto_dup; native_sum_dict_* positives), and the
    # fixtures use a `Dict[Pt, Shape]`, the one dict ctype (CT_DICT_STRUCT)
    # with no per-value dup, so the NAMED decline still has a reachable shape.
    ("why_not_native_sum_dict_spawn_arg_boundary",
     "spawn_arg_sum_dict_boundary.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: main@\d+: a dict of a sum/protocol type does not "
      r"cross a spawn argument boundary yet"],
     [r"this spawn argument does not cross the task boundary natively"], 1),
    ("why_not_native_sum_dict_await_result_boundary",
     "await_result_sum_dict_boundary.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: main@\d+: a dict of a sum/protocol type does not "
      r"cross an `await` result boundary yet"],
     [r"this `await` result type does not cross the task boundary"], 1),
    # The Domain-body line-bearing generic (the gap the gate's own comment
    # recorded as remaining): the trace must reach the failing STATEMENT's
    # line inside a `with Domain()`, in addition to the with's own relay.
    ("why_not_native_domain_stmt_line", "held_range_in_domain.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"decline: main@\d+: this Domain-body statement does not lower",
      r"decline: main@\d+: a statement in the Domain body does not lower"],
     [], 1),
    # THE S5->S7 FENCE, fully graduated by S7b (rows move, never
    # delete): a complex call as a direct BINDING lowers now (its own
    # rows below); this fixture's call NESTED inside float(...) binds
    # first since gitea #310, so the row is positive.
    ("lang_extern_runtime_nested_call_lowers", "extern_runtime_fence.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [r"Generated from domain\.velo"], [r"decline:"], 0),
    # GRADUATED (S7b-3): the str-arg noreturn fence probe now LOWERS —
    # the wrapper deep-copies via velo__extern_strdup and the job keeps
    # the copy forever (the mainloop-borrow posture the VM already had).
    # The decline row moved here per the graduation convention; the
    # remaining noreturn fence (a native-struct argument) GRADUATED too
    # — see lang_extern_noreturn_struct_arg_lowers below.
    ("lang_extern_noreturn_str_arg_lowers", "extern_noreturn_str_arg.velo",
     ["--quiet", "--emit-c"],
     [r"velo__extern_strdup\(\s*velo__p\d",
      r"velo_extnrt_\w+\(velo__err,"], [], 0),
    ("lang_extern_noreturn_str_arg_compiles", "extern_noreturn_str_arg.velo",
     ["--quiet", "--emit-c", "--check"],
     [], [], 0),
    # GRADUATED (S7b-3 residue): the native-struct-argument noreturn
    # fence probe promised above now LOWERS too — the wrapper packs the
    # struct field-by-field into the arg block's own embedded C-layout
    # member and the trampoline passes its address to the real symbol.
    # PARITY (native == VM) and ASan-clean were proven by hand
    # (VELO_EXTERN_SCHEDULERS=1 tools/parity.sh /
    # tools/parity-asan.sh on extern_noreturn_struct_arg.velo — both
    # report 'still here, tv_sec=0 tv_nsec=0'/rc=0; a SEPARATE by-hand
    # probe without runtime= on the same struct declaration, which does
    # write back, is what actually proves the field LAYOUT — see the
    # fixture's own docstring for why: noreturn's own fire-and-forget
    # shape has no return channel to wire into an automated stdout-diff
    # ctest row (the same reason extern_noreturn_mainloop.velo's RUN
    # half above is a recorded hand-run rather than a ctest case), and,
    # not writing back, it cannot by itself distinguish a correctly laid
    # out struct from a corrupting one either. The COMPLEX twin GRADUATED
    # too (scheduler-scale Slice A) — see extern_complex_native_struct_arg.velo
    # below (now the divergence-catching fixture, since a complex caller
    # DOES resume and could otherwise observe a writeback the two
    # backends disagreed about) and noreturn_extern_signature_ok's /
    # complex_extern_signature_ok's docs in codegen_classify_call.c.
    ("lang_extern_noreturn_struct_arg_lowers",
     "extern_noreturn_struct_arg.velo", ["--quiet", "--emit-c"],
     [r"velo__a->velo__a0\.tv_sec = \(int64_t\)velo__p0->tv_sec;",
      r"velo__a->velo__a0\.tv_nsec = \(long\)velo__p0->tv_nsec;",
      r"&velo__a->velo__a0, \(int32_t\)velo__a->velo__a1\)",
      r"velo_extnrt_\w+\(velo__err,"], [], 0),
    ("lang_extern_noreturn_struct_arg_compiles",
     "extern_noreturn_struct_arg.velo",
     ["--quiet", "--emit-c", "--check"], [], [], 0),
    # A decline raised on a NAMELESS node still names its declaration. The
    # plain-block gate passes the failing STATEMENT (which is where the useful
    # line comes from), and a statement has no name — so this trace printed
    # `decline: ?@10`, answering "which rule" and "which line" but not "which
    # declaration", the question the flag exists for. The negative pattern is
    # the teeth: `?@` must not appear at all.
    ("why_not_native_names_the_declaration", "why_not_native_names_decl.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     # The teeth are the NAME plus the negative below, not the rule wording —
     # the sibling row above already pins that text, and pinning it twice makes
     # a reworded rule fail two rows for one change.
     [r"decline: main@\d+:",
      r"decline: main@\d+: task does not lower",
      r"error: the C backend cannot natively compile this program"],
     [r"decline: \?@"], 1),
    # A decline raised while gating ANOTHER declaration's body is named after
    # THAT declaration. The generator gate walks the generator's body during the
    # consumer's gate, so the scope has to follow — otherwise the trace prints
    # the consumer's name against a line inside the generator, which is a WRONG
    # answer rather than a missing one. The negative is the misattribution
    # itself: `main` must not be blamed for a statement it does not contain.
    ("why_not_native_names_the_callee", "why_not_native_names_callee.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     # The TEETH is `gen@` appearing at all: without the scope push the
     # generator's statements are named after the consumer and `gen` never
     # appears. A negative on `main@` cannot serve here — `main` legitimately
     # declines for its OWN `for` statement, and the two are told apart only by
     # the line number, which moves whenever this fixture is edited.
     [r"decline: gen@\d+:",
      r"decline: main@\d+: task does not lower",
      r"error: the C backend cannot natively compile this program"],
     [r"decline: \?@"], 1),
    # And it is OPT-IN: the same program without the flag says only that it cannot
    # lower. This is the row with the teeth — a trace that printed unconditionally
    # would be noise on every legitimate decline, and there are many (a gate is
    # asked about constructs that then lower another way).
    ("why_not_native_is_opt_in", "why_not_native.velo",
     ["--quiet", "--emit-c"],
     [r"error: the C backend cannot natively compile this program"],
     [r"decline:"], 1),
    # gitea #130: a TRYPROP-wrapped sync-call-to-async root (`r: T = f() !`)
    # in a `for`/`if` body used to pass async_branch_ok's gate SILENTLY (its
    # generic plain-statement fallback admits it: native_stmt_ok's own
    # LET/TRYPROP arm calls call_to_async_ok itself, and node_has_async never
    # flags a bare call as async) and fail only at EMISSION with a generic,
    # unnamed catch-all. The teeth are the NEGATIVE: that old message must
    # never appear again now that the gate declines this shape by name.
    # GRADUATED by gitea #474: the shape now LOWERS (the walker hoists a
    # parking `!` operand in every block context), so the row now pins that
    # it emits with NO decline line at all — and still never the old
    # catch-all. Run and diffed by native_sync_call_async_tryprop_loop_lowers.
    ("why_not_native_tryprop_loop_root", "sync_call_tryprop_loop_declines.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [],
     [r"decline:", r"cannot natively compile",
      r"unsupported async construct in a branch / Domain body"], 0),
    # gitea #130 review: the identical shape one level inward -- a loop
    # NESTED inside a `with Domain()`. domain_branch_ok's own
    # CG_STMT_TRYPROP_ROOT arm had the same drift and it was WORSE: it
    # admitted with no check at all, and (verified by hand with a C
    # compiler, which this black-box row cannot invoke) the emitted C does
    # not compile at all ("implicit declaration of function") rather than
    # merely failing to lower. Same fix, same shared predicate, same named
    # decline.
    # GRADUATED by gitea #474 (see the row above).
    ("why_not_native_tryprop_domain_loop_root",
     "sync_call_tryprop_domain_loop_declines.velo",
     ["--quiet", "--emit-c", "--why-not-native"],
     [],
     [r"decline:", r"cannot natively compile",
      r"unsupported async construct in a branch / Domain body"], 0),
    # @deprecated crosses a module boundary: a library deprecates a task and its
    # importing CALLER is warned (the point of the attribute). Prints 25.
    ("diag_deprecated_across_import", "deprecated_app.velo", ["--quiet", "--print-result"],
     [r"warning: task 'area' is deprecated: use area_v2 instead", r"^25$"],
     [r"task 'area_v2' is deprecated"], 25),
    # A whole MODULE can be @deprecated: importing one warns ONCE, at the import,
    # and not again at each of the two calls to the task it exports.
    ("diag_deprecated_module_import", "deprecated_mod_app.velo", ["--quiet", "--print-result"],
     [r"deprecated_mod_app\.velo:8:1: warning: module 'deprecated_mod_lib' is "
      r"deprecated: use deprecated_mod_new instead", r"^25$"],
     [r"task 'area' is deprecated"], 25),
    ("diag_deprecated_module_promoted", "deprecated_mod_app.velo",
     ["--quiet", "--warnings-as-errors"],
     [r"error: module 'deprecated_mod_lib' is deprecated"], [r"^25$"], 1),
    # Running a deprecated module directly is a use of it: warn once, at the top
    # of the file — and it still runs (prints 9).
    ("diag_deprecated_module_run_directly", "deprecated_mod_entry.velo",
     ["--quiet", "--print-result"], [r"deprecated_mod_entry\.velo:1:1: warning: this module is "
                   r"deprecated: use deprecated_mod_new instead", r"^9$"],
     [r"error:"], 9),
    # The `@` ACTIONS: `@compile_note` / `@compile_warning` report the author's
    # message verbatim, where the attribute stands, and the program still runs
    # (prints 3).
    ("action_note_and_warning", "actions.velo", ["--quiet", "--print-result"],
     [r"actions\.velo:4:1: note: revisit once the SPSC bus lands",
      r"actions\.velo:5:1: warning: this path is unmaintained", r"^3$"],
     [r"error:"], 3),
    # …and they are real tiers, so the promotion flags apply to them.
    ("action_note_promoted", "actions.velo", ["--quiet", "--notes-as-errors"],
     [r"error: revisit once the SPSC bus lands"], [r"^3$"], 1),
    # An action fires as the compiler READS it — before the type check. So the
    # `@compile_error` is reported, and the type error in the stub it guards
    # (`returning str from a task declared to return int`) never is.
    ("action_error_precedes_the_check", "action_error.velo", ["--quiet"],
     [r"action_error\.velo:4:1: error: the matrix backend is not implemented "
      r"on this target"], [r"returning str", r"^3$"], 1),
    # An IMPORTED module's action fires as that file is read, and is attributed
    # to it — not to the entry file. Prints 25.
    ("action_across_import", "action_app.velo", ["--quiet", "--print-result"],
     [r"action_lib\.velo:4:1: warning: action_lib is unmaintained; prefer "
      r"action_lib2", r"^25$"], [r"action_app\.velo:\d+:\d+: warning:"], 25),
    # gitea #635: an imported module's own `struct Ident` is not the curated
    # `ast.Ident` -- the macro bridge takes its decls from the `ast` module
    # alone, so the expression macro expands unchanged (prints 11, returns
    # 4 + 11; a bridge that took the shadow aborted a Debug build).
    ("macro_bridge_module_shadow", "macro_shadow_app.velo",
     ["--quiet", "--print-result"], [r"^11$", r"^15$"], [r"internal error"], 15),
    # --quiet-result maps main's result to the process EXIT STATUS. An enum
    # result exits with its integer value masked to 0-255 (WARN = 7), like an
    # int — and the value is NOT printed to stdout (the filter-style program
    # owns it). Guards the enum/char masking added alongside enum-returning main.
    ("quiet_result_enum", "quiet_result_enum.velo", ["--quiet-result",
     "--quiet"], [], [r"^7$"], 7),
    # A char result exits with its code point masked ('A' = 65).
    ("quiet_result_char", "quiet_result_char.velo", ["--quiet-result",
     "--quiet"], [], [r"^65$"], 65),
]


# Diag-table rows that call through libffi (the S6b dispatch rows): skipped
# on a build without it, like NEEDS_FFI does for the lang table.
NEEDS_FFI_DIAG = {"lang_extern_complex_dispatch",
                  "lang_extern_complex_requires_tier",
                  "lang_extern_noreturn_mainloop",
                  "lang_extern_complex_deadline",
                  "lang_extern_complex_child_cancel",
                  "lang_extern_gi_enumerate",
                  "lang_gi_emit_ticks",
                  "lang_extern_view_chan_elem_runs",
                  "lang_extern_handle_chan_movers",
                  "lang_gi_signal_cancel",
                  "lang_gi_error_view",
                  "lang_gi_checksum_array",
                  "lang_gtk_hello",
                  "lang_gtk4_hello",
                  "lang_pq_connect_fail",
                  "lang_pq_timeouts",
                  "lang_pq_connect_timeout_zero",
                  "lang_pq_conninfo_timeout_refused",
                  "lang_pq_statement_timeout_options",
                  # PQ-ASYNC: both RUN the fixture (the tier row
                  # dispatches, the no-tier row must reach the dispatch
                  # site to be refused there), so both need libffi. The
                  # --emit-c decline row does not — the C backend needs
                  # no FFI to refuse a program.
                  "lang_pq_async_fail",
                  "lang_pq_async_requires_tier",
                  # CPLX-CALLEE-HANDLES: the two RUN rows dispatch on the
                  # tier. Their --emit-c/--check siblings and the two
                  # decline rows do not — the C backend needs no FFI.
                  "lang_extern_complex_callee_handle",
                  "lang_extern_complex_callee_domain",
                  # gitea #90 part 1: the retargeted struct-RESULT row
                  # RUNS the fixture through the VM's dispatch, so it
                  # needs the tier exactly as its handle sibling does;
                  # its --emit-c/--check sibling does not.
                  "lang_extern_complex_callee_native_ret_runs",
                  # gitea #90 part 2: the argument row's twin, same
                  # reason — it RUNS the fixture through the VM's
                  # dispatch.
                  "lang_extern_complex_callee_native_arg_runs",
                  # CPLX-LOOP-ROOT: the container-position run rows and
                  # the nested-expression (nonroot) row dispatch on the
                  # tier too.
                  "lang_extern_complex_callee_loop",
                  "lang_extern_complex_callee_loop_domain",
                  "lang_extern_complex_callee_branch",
                  "lang_extern_complex_callee_for",
                  "lang_extern_complex_callee_nonroot",
                  # scheduler-scale Slice A: the two "_runs" rows actually
                  # DISPATCH a runtime="complex" call through the VM (the
                  # divergence-catching fixture and its ordinary
                  # companion) — their --emit-c/--check/--why-not-native
                  # siblings do not need FFI, matching every other row
                  # above.
                  "lang_extern_complex_native_struct_arg_runs",
                  "lang_extern_complex_native_struct_arg_ordinary_runs",
                  # scheduler-scale Slice B: same reason — the RESULT
                  # fixture's "_runs" row dispatches too; its
                  # --emit-c/--check/--why-not-native siblings (including
                  # the oversize decline, which never reaches a dispatch)
                  # do not need FFI.
                  "lang_extern_complex_native_struct_result_runs",
                  "extern_complex_struct_bind_converts_runs"}

# Diag rows that shell the emit-check compiler: run on POSIX only (an MSVC
# build's --check needs systest/msvc.py's environment, a follow-up).
NEEDS_POSIX_DIAG = {"lang_extern_noreturn_compiles",
                    "lang_extern_noreturn_method_compiles",
                    "lang_extern_complex_compiles",
                    "lang_extern_complex_uncalled_compiles",
                    "lang_extern_complex_handle_compiles",
                    "lang_extern_complex_deadline_compiles",
                    "lang_extern_complex_str_arg_compiles",
                    "lang_extern_complex_none_compiles",
                    "lang_extern_complex_callee_handle_compiles",
                    "lang_extern_complex_callee_native_ret_compiles",
                    "lang_extern_complex_callee_native_arg_compiles",
                    "lang_extern_complex_callee_domain_compiles",
                    "lang_extern_complex_callee_loop_compiles",
                    "lang_extern_complex_callee_loop_domain_compiles",
                    "lang_extern_noreturn_str_arg_compiles",
                    "lang_extern_noreturn_struct_arg_compiles",
                    "lang_extern_complex_native_struct_arg_compiles",
                    "lang_extern_complex_native_struct_arg_ordinary_compiles",
                    "lang_extern_complex_native_struct_result_compiles"}

# Diag rows whose fixture binds lib="sqlite3" (the run dlopens it; the
# emit-check compiles its header) — skipped without the dev package.
NEEDS_SQLITE3_DIAG = {"lang_extern_complex_deadline",
                      "lang_extern_complex_deadline_compiles"}

# Diag rows whose fixture dlopens libgirepository (gitea #35).
NEEDS_GI_DIAG = {"lang_extern_gi_enumerate"}

# Diag rows whose fixture dlopens GLib itself (GI 7a's mainloop round
# trip) or its gio/gobject stacks (7b's signal round trip). Detection
# mirrors _have_girepository: the loader's own answer. One probe covers
# all three libs — Debian ships them in a single runtime package, and a
# box with libglib but not libgobject is not a configuration that
# exists.
NEEDS_GLIB_DIAG = {"lang_gi_emit_ticks", "lang_gi_signal_cancel",
                   "lang_gi_error_view", "lang_gi_checksum_array",
                   "lang_gtk_hello", "lang_gtk4_hello"}


def _have_gtk3():
    try:
        import ctypes.util
        return ctypes.util.find_library("gtk-3") is not None
    except Exception:
        return False


def _have_gtk4():
    """GTK4-NATIVE: the GTK 4 twin of the probe above, and the same
    SKIP-only posture — find_library asks ldconfig, so a box that
    cannot answer loses coverage rather than turning red."""
    try:
        import ctypes.util
        return ctypes.util.find_library("gtk-4") is not None
    except Exception:
        return False


# The slice-8 demo dlopens GTK 3. Runtime probe only: the fixture
# SELF-skips on a displayless box (its gtk_init_check arm), so the
# guard covers just the dlopen.
NEEDS_GTK3_DIAG = {"lang_gtk_hello"}

# ...and its GTK 4 twin, same reasoning. Separate sets because the two
# libraries are separately installable: this box has GTK 3 runtime-only
# and GTK 4 with headers, which is exactly the split the two fixtures
# exist to cover.
NEEDS_GTK4_DIAG = {"lang_gtk4_hello"}


def _have_glib_dev():
    """The GI parity rows COMPILE emitted C, so they need glib's DEV
    headers — a runtime .so.0 probe (the _have_glib below) is true on
    essentially every Linux desktop and turned a headerless box RED,
    not skipped (review Should-fix: parity.sh exits 4 when
    --include-flags prints nothing). Gate on the exact pair the compile
    consumes, the same hardcoded-literal posture as inc_glib_two_dirs
    (a wrong-arch box skips — never a false red)."""
    return (os.path.isdir("/usr/include/glib-2.0") and
            os.path.isdir("/usr/lib/x86_64-linux-gnu/glib-2.0/include"))


def _have_gtk4_dev():
    """GTK4-NATIVE: the GTK 4 parity row COMPILES emitted C against
    <gtk/gtk.h>, so a runtime .so.1 probe is not the question — the
    same lesson _have_glib_dev records, where a headerless box went RED
    instead of skipping. Gate on the include-dir PAIR the compile
    actually consumes, the same hardcoded-literal posture: GTK's own
    prefix plus graphene's GENERATED config libdir, which is the one
    companion of the eight that is arch-spelled and therefore the one a
    wrong-arch box would miss. glib's pair is checked too, since
    <gtk/gtk.h> pulls <glib.h> — a box with GTK 4 headers but no GLib
    ones is not a configuration that exists, but the compile would fail
    rather than skip if it did."""
    return (_have_glib_dev() and
            os.path.isdir("/usr/include/gtk-4.0") and
            os.path.isdir("/usr/lib/x86_64-linux-gnu/graphene-1.0/include"))


def _have_glib():
    try:
        import ctypes.util
        # All three sonames the glib-family fixtures dlopen — probing
        # only glib-2.0 traded the SKIP-only posture for a Debian
        # assumption (review nit: gi_signal_cancel needs gio + gobject).
        return all(ctypes.util.find_library(n) is not None
                   for n in ("glib-2.0", "gobject-2.0", "gio-2.0"))
    except Exception:
        return False

# Diag rows whose fixture dlopens libpq (gitea #41) — same runtime
# detection posture as GI's.
NEEDS_PQ_DIAG = {"lang_pq_connect_fail", "lang_pq_timeouts",
                 "lang_pq_connect_timeout_zero",
                 "lang_pq_conninfo_timeout_refused",
                 "lang_pq_statement_timeout_options",
                 "lang_pq_free_lowers",
                 "lang_pq_str_array_lowers", "lang_pq_async_fail",
                 "lang_pq_async_requires_tier"}

# Diag RUN rows that need a HOST Linux library (GLib/GI/GTK/libpq) which a
# Windows target does not have: the _have_* probes above ask the HOST python's
# loader, which under wine answers for Linux, not for the PE binary under test.
# Skip by TARGET so a wine/MSVC run reports a reason instead of failing on
# LoadLibrary error 126 (gitea #129 S3a: the MinGW libffi made these reachable).
NEEDS_HOST_LIBS_DIAG = (NEEDS_GI_DIAG | NEEDS_GLIB_DIAG | NEEDS_PQ_DIAG)

# Fixtures that bind POSIX-only libc by lib="c": `pause` (no Windows twin),
# `getpwuid` (<pwd.h>), `timespec_get` / `mktime` (UCRT exports them under other
# spellings -- _timespec64_get / _mktime64 -- and with a different struct
# timespec layout, so the fixture's struct would not mean the same thing).
# A Windows target skips the diag rows that RUN them (an --emit-c row binds
# nothing) and codegen_parity.py's runtime-extern parity tier.
NEEDS_POSIX_LIBC = {"extern_noreturn_mainloop.velo",
                    "extern_complex_native_struct_arg.velo",
                    "extern_complex_native_struct_arg_ordinary.velo",
                    "extern_view_copy.velo"}
NEEDS_POSIX_LIBC_REASON = ("binds POSIX libc symbols the UCRT does not export "
                           "under those names")



# GI is detected HERE, at runtime, via the loader's own mechanism
# (ctypes asks ldconfig) rather than CMake's find_library — the VM needs
# only the RUNTIME .so.1, which most user boxes (this dev box included)
# carry without the -dev symlink find_library requires. SKIP-only: on a
# box where find_library itself cannot answer (musl without an ldconfig
# cache), this returns False and coverage is lost, never a false red —
# hence the message says "not detected", not "not present".
def _have_girepository():
    try:
        import ctypes.util
        return ctypes.util.find_library("girepository-1.0") is not None
    except Exception:
        return False


def _have_libpq():
    try:
        import ctypes.util
        return ctypes.util.find_library("pq") is not None
    except Exception:
        return False


def run_lang_diag_tests(binary_path, have_ffi=True, have_sqlite3=True):
    """Black-box tests of the compile-time diagnostic tiers + promotion flags."""
    passed = 0
    failed = 0

    print(f"\n🩺 Running {len(LANG_DIAG_TEST_CASES)} diagnostic system test "
          "cases.\n")

    for name, lang_file, args, required, forbidden, expect_rc in \
            _in_shard(LANG_DIAG_TEST_CASES):
        if name in NEEDS_FFI_DIAG and not have_ffi:
            print(f"⏭️  SKIP: {name} (this build has no libffi)")
            continue
        if name in NEEDS_SQLITE3_DIAG and not have_sqlite3:
            print(f"⏭️  SKIP: {name} (no sqlite3 on this box)")
            continue
        if common.TARGET_WINDOWS and name in NEEDS_HOST_LIBS_DIAG:
            print(f"⏭️  SKIP: {name} (needs a host Linux library the "
                  "Windows target does not have)")
            continue
        if (common.TARGET_WINDOWS and lang_file in NEEDS_POSIX_LIBC
                and "--emit-c" not in args):
            print(f"⏭️  SKIP: {name} ({NEEDS_POSIX_LIBC_REASON})")
            continue
        if name in NEEDS_GI_DIAG and not _have_girepository():
            print(f"⏭️  SKIP: {name} (libgirepository not detected)")
            continue
        if name in NEEDS_GLIB_DIAG and not _have_glib():
            print(f"⏭️  SKIP: {name} (GLib not detected)")
            continue
        if name in NEEDS_GTK3_DIAG and not (_have_glib() and _have_gtk3()):
            print(f"⏭️  SKIP: {name} (GTK 3 not detected)")
            continue
        if name in NEEDS_GTK4_DIAG and not (_have_glib() and _have_gtk4()):
            print(f"⏭️  SKIP: {name} (GTK 4 not detected)")
            continue
        if name in NEEDS_PQ_DIAG and not _have_libpq():
            print(f"⏭️  SKIP: {name} (libpq not detected)")
            continue
        # STRUCTURAL, not only the hand-kept set: `--check` shells out to a C
        # compiler and is refused on Windows by the binary itself ("--check is
        # POSIX-only"), so ANY diag row that passes it is POSIX-only whether or
        # not someone remembered to list it. The #108 slice added a `_lowers`
        # row carrying --check and the maintainer's Visual Studio ctest went
        # red on exactly that one row (2026-09-18); the MinGW build under wine
        # reproduced it byte for byte. The set above stays as documentation of
        # the historical members; the rule below is what gates.
        if common.TARGET_WINDOWS and (name in NEEDS_POSIX_DIAG or "--check" in args):
            print(f"⏭️  SKIP: {name} (emit-check is POSIX-only)")
            continue
        print(f"🏃 Running [{name}]...")

        cmd = [binary_path] + args + [str(SCRIPT_DIR / lang_file)]
        try:
            result = run_capped(
                cmd, **TEXT_UTF8, timeout=t(10)
            )
        except subprocess.TimeoutExpired:
            print(f"❌ FAIL: {name} ({timeout_note(10)})")
            failed += 1
            print("-" * 40)
            continue

        combined = result.stdout + result.stderr
        errors = []

        if result.returncode != expect_rc:
            errors.append(
                f"Expected exit code {expect_rc}, got {result.returncode}"
            )

        missing = missing_patterns(combined, required)
        if missing:
            errors.append(
                "Missing expected patterns:\n"
                + "\n".join(f"  /{p}/" for p in missing)
            )

        present = [p for p in forbidden
                   if re.search(p, combined, re.MULTILINE)]
        if present:
            errors.append(
                "Forbidden patterns present:\n"
                + "\n".join(f"  /{p}/" for p in present)
            )

        if not errors:
            print(f"✅ PASS: {name}")
            passed += 1
        else:
            print(f"❌ FAIL: {name}")
            for err in errors:
                print(f"   -> {err}")
            print(f"--- Got (stdout+stderr) ---\n{combined.strip()}")
            failed += 1

        print("-" * 40)

    print(f"\n📊 Diagnostic Test Summary: {passed} passed, {failed} failed.")
    return 0 if failed == 0 else 1


# Non-interactive `velo <prog.velo>` scenarios: compile + run a domain.velo
# program on the bytecode VM, reading the source via the cooperative file API.
# All are run with `--quiet`, so stdout is just the scalar result of main();
# outputs are pinned to the real values the language produces today.
# (name, lang_file, base_dir, required_regexes, forbidden_regexes, expect_rc)
# Cases whose VM run needs libffi: they reach the platform's C through the
# standard library's `@extern` bindings, and without libffi the VM cannot call a
# C symbol (a -DVELO_EXTERN=OFF build, or one where CMake found no libffi). Such
# a build keeps those modules working on the C backend — codegen emits a direct
# call and needs no libffi — but the VM cannot run them, and the codegen-parity
# suite compares against the VM. So both suites skip these rather than fail on
# what is a supported configuration. `math` is not among them: its bindings are
# builtin-registry rows, which the VM calls without libffi.
# Cases needing the OPTIONAL sqlite3 system library: the VM dlopens it through
# the `lib="sqlite3"` alias and the emitted C links it, so neither backend can
# run them without it. A machine without sqlite3 is supported, so both suites
# skip rather than fail — the same posture as NEEDS_FFI above.
# A showcase run at its documented size: its budget in seconds (default 10).
# calc_flat's 50k calls take ~5 s on a Linux Debug VM, >10 s on MSVC Debug.
# lang_html_parse_big: the VM parses 1.1 MB in about 12 s on an idle box, 60 s
# or more beside a loaded ladder and the parity group's second worker. The
# xml rows: about 7 s and 25 s on an idle box's Debug VM, the same headroom;
# the streamed file about 2 s.
SLOW_ROWS = {"lang_example_calc_flat": 60, "lang_html_parse_big": 120,
             "lang_html_render_big": 60, "lang_rewind_spares": 60,
             "lang_xml_parse_big": 120, "lang_xml_hostile_big": 240,
             "lang_xml_stream_file": 60}

NEEDS_SQLITE3 = {"lang_example_sqlite3"}

# gitea #426: the CUDA example's NO-GPU twin. Where CMake found CUDA the
# example runs under tools/cuda_gate.sh instead (both backends, exact values,
# one GPU user at a time); everywhere else -- the travel box, wine -- THIS row
# runs it and requires the clean skip: `cuda.is_available()` is False (no
# libcuda / nvcuda.dll, sys.has_library), the program prints why and exits 77.
NEEDS_NO_CUDA = {"lang_example_cuda_hello_no_gpu"}
# gitea #1698: the OpenCL example's twin, the same rule (tools/opencl_gate.sh
# runs it where CMake found OpenCL; `opencl.is_available()` is False without
# an ICD loader, a platform or a device). Under wine (win_system_tests, no
# `gpu` lock) wine's opencl.dll usually bridges to the host's driver: the row
# then runs on the host GPU and passes on the exact success line below.
NEEDS_NO_OPENCL = {"lang_example_opencl_hello_no_gpu"}

# gitea #1429: the Metal example's no-device twin. On macOS the example runs
# under tools/metal_gate.sh instead (both backends, exact values, one GPU user
# at a time); everywhere else the shim is the no-device stub
# (src/velo/lib/metal_stub.c) and THIS row requires the clean skip.
NEEDS_NO_METAL = {"lang_example_metal_hello_no_gpu"}

NEEDS_FFI = {"lang_example_term_progress", "lang_example_tui_top",
             "shell_top_frame", "shell_edit_frames", "shell_syntax_modes",
             "lang_example_extern_out", "lang_example_extern_view",
             "lang_example_extern_bool", "lang_example_sqlite3",
             "lang_extern_view_spawn", "lang_example_ws_echo",
             "lang_chan_cell_elem_movers", "lang_extern_view_chan_elem",
             "lang_extern_handle_chan_native", "lang_print_handle_container",
             "lang_extern_handle_chan_forin_select",
             "lang_extern_handle_chan_movers_native",
             "lang_example_cuda_hello_no_gpu",
             "lang_example_metal_hello_no_gpu",
             "lang_example_opencl_hello_no_gpu"}

# The ONE example that stays off the Windows target: `echo_server.velo`
# demonstrates AF_UNIX (a filesystem-path socket), and `listen(path)` /
# `connect(path)` are a deliberate IoError refusal there (gitea #129 DEC-129-5;
# the only in-tree AF_UNIX consumer is the fork-based `--shell`, POSIX anyway).
# Every TCP socket example runs on Windows since #129 S1 (Winsock arm of
# velo_ipc + the WSAPoll io backend) and S2 (the sweep that deleted the old
# blanket NEEDS_POSIX_SOCKETS set); `tcp_echo` is the end-to-end pin. The two
# other former AF_UNIX rows (`socket_accept_if`, `socket_owner_child`) pin a
# park SHAPE, not the address family, so S2 converted them to listen(0) TCP.
NEEDS_AF_UNIX = {"lang_example_echo_server"}

# THE WINE-SWEEP READ FRAME (R-SMALL, 2026-08-22), recorded where the
# next sweeper will look. 30 rows failed under wine; NONE survived as a
# skip-worthy class, in three artifact families: (1) the sockets rows
# run-and-fail because the runner detects the LINUX host; (2) the
# *_compiles rows run for the same host-detection reason and the exe
# refuses --check; (3a) rows keyed on --have-ffi/--have-sqlite3 ran
# because a flag-less direct run_tests.py invocation defaults both to 1
# (ctest passes them from the build config — pass them by hand too, per
# the CLAUDE.md recipe), while (3b) the GLib/GTK/pq rows gate on HOST
# probes (_have_glib_dev and friends) that saw the Linux box's own
# libraries. The one row family that looked like a real Windows gap
# (extern_view's localeconv) was a fixture bug instead: a no-lib=
# binding resolves through the HOST PROCESS handle, which on Windows
# reads velo.exe's export table and never finds imported CRT names —
# fixed with lib="c" on the binding (review Blocker: the first version
# of this note misread the symbol as POSIX-only getpwuid and paid with
# a skip; localeconv is C89 and both Windows CRTs export it).


# The shell's own views (lang_shell.py), run like any row above.
LANG_TEST_CASES += SHELL_VIEW_CASES


# `--shard=K/N` (1-based K): the ROW-LEVEL split for the two groups too big
# to be one parallel unit under wine (lang ~211 s, diag ~76 s of a ~363 s
# serial run, measured 2026-10-02). Only the groups that iterate a case
# TABLE read it -- run_lang_tests and run_lang_diag_tests -- so a shard of
# one of those runs every Nth row, and the N shards together run each row
# exactly once. Every other group ignores it; tools/win_system_tests.sh
# never passes --shard to a run that includes one.
SHARD_INDEX = 0
SHARD_COUNT = 1


def _in_shard(rows):
    """The rows of @p rows this process's `--shard=K/N` owns (all of them
    when no shard was given): every Nth row by POSITION. The split is even
    by row COUNT, not by COST -- measured 2026-10-02, the two CPU-heavy
    examples (ackermann at index 0, mandelbrot at 114) share a bucket, so
    one lang shard runs ~70 s and the other two ~2 s. It does not matter
    today: the gate's wall clock is its slowest shard, which is the
    every-other-group shard (~75 s), not lang. A name hash was tried and
    collides the same two rows, so if lang ever becomes the slowest shard,
    split by MEASURED cost (a heavy-row list), not by a different hash."""
    rows = common.smoke_rows(rows)
    return [r for i, r in enumerate(rows) if i % SHARD_COUNT == SHARD_INDEX]


def run_lang_tests(binary_path, have_ffi=True, have_sqlite3=True):
    """Black-box tests of `velo <prog.velo>` (the domain.velo VM)."""
    passed = 0
    failed = 0

    # Resolve the binary to an absolute path: a temp-cwd case (below) changes the
    # working directory, which would otherwise break a relative binary path.
    binary_path = str(Path(binary_path).resolve())

    print(f"\n🧮 Running {len(LANG_TEST_CASES)} language system test cases.\n")

    for case in _in_shard(LANG_TEST_CASES):
        name, lang_file, base_dir, required, forbidden, expect_rc = case[:6]
        stdin_text = case[6] if len(case) > 6 else None  # optional piped stdin
        temp_cwd = case[7] if len(case) > 7 else False  # run in a scratch dir

        if name in NEEDS_SQLITE3 and not have_sqlite3:
            print(f"⏭️  SKIP {name} (no sqlite3 on this system)")
            continue
        if name in NEEDS_NO_CUDA and common.HAVE_CUDA:
            print(f"⏭️  SKIP {name} (CUDA found: tools/cuda_gate.sh runs it)")
            continue
        if name in NEEDS_NO_METAL and common.HOST_MACOS:
            print(f"⏭️  SKIP {name} (macOS: tools/metal_gate.sh runs it)")
            continue
        if name in NEEDS_NO_OPENCL and common.HAVE_OPENCL:
            print(f"⏭️  SKIP {name} (OpenCL found: tools/opencl_gate.sh "
                  "runs it)")
            continue
        if name in NEEDS_FFI and not have_ffi:
            print(f"⏭️  SKIP: {name} (this build has no libffi)")
            continue
        # AF_UNIX path sockets are a Windows refusal (DEC-129-5); TCP sockets
        # run there (gitea #129 S1/S2). Naming the set explicitly (rather than
        # "skip anything with stdin_text or temp_cwd") is what keeps the file
        # cases (backlog #54) and the TCP cases running.
        if name in NEEDS_AF_UNIX and common.TARGET_WINDOWS:
            print(f"⏭️  Skipping [{name}] (AF_UNIX path sockets are a "
                  "Windows refusal, DEC-129-5).")
            continue
        print(f"🏃 Running [{name}]...")

        # --print-result (gitea #271): this suite exists to check main's
        # COMPUTED VALUE against `required` (the auto-print's whole reason
        # for being, per its own history) — restoring the pre-#271 default
        # explicitly here is exactly the flag's documented interactive/
        # testing use, not a workaround.
        cmd = [binary_path, "--quiet", "--print-result",
               str(base_dir / lang_file)]
        # A file-writing program runs in a throwaway directory so it doesn't
        # litter the tree; the .velo is loaded by absolute path regardless.
        run_dir = common.mkdtemp() if temp_cwd else None
        budget = SLOW_ROWS.get(name, 10)
        try:
            result = run_capped(cmd, input=stdin_text, cwd=run_dir,
                                **TEXT_UTF8, timeout=t(budget))
        except subprocess.TimeoutExpired:
            print(f"❌ FAIL: {name} ({timeout_note(budget)})")
            failed += 1
            print("-" * 40)
            continue

        combined = result.stdout + result.stderr
        errors = []

        # A no-GPU twin on a box CMake judged CUDA-less can still reach a GPU
        # (the driver's libcuda.so.1 and an NVRTC runtime, without the -dev
        # symlink or the headers find_library/find_path need): the program's
        # own probe then RUNS it. The exact success line is as good an answer
        # as the skip, so it passes too (review S2).
        if ((name in NEEDS_NO_CUDA or name in NEEDS_NO_OPENCL)
                and result.returncode == 0
                and re.search(r"^checked 1048576 elements on the GPU: 0 wrong$",
                              result.stdout, re.MULTILINE)):
            print(f"✅ PASS: {name} (a GPU was reachable after all: ran it)")
            passed += 1
            print("-" * 40)
            continue

        if result.returncode != expect_rc:
            errors.append(
                f"Expected exit code {expect_rc}, got {result.returncode}"
            )

        missing = missing_patterns(combined, required)
        if missing:
            errors.append(
                "Missing expected patterns:\n"
                + "\n".join(f"  /{p}/" for p in missing)
            )

        present = [p for p in forbidden
                   if re.search(p, combined, re.MULTILINE)]
        if present:
            errors.append(
                "Forbidden patterns present:\n"
                + "\n".join(f"  /{p}/" for p in present)
            )

        if not errors:
            print(f"✅ PASS: {name}")
            passed += 1
        else:
            print(f"❌ FAIL: {name}")
            for err in errors:
                print(f"   -> {err}")
            print(f"--- Got (stdout+stderr) ---\n{combined.strip()}")
            failed += 1

        if run_dir:
            shutil.rmtree(run_dir, ignore_errors=True)
        print("-" * 40)

    print(f"\n📊 Language Test Summary: {passed} passed, {failed} failed.")
    return 0 if failed == 0 else 1
