# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""The codegen-parity system group, and the codegen helpers every group that
compiles emitted C reuses (CODEGEN_DRIVER, _extern_link_libs,
_load_codegen_cflags...). Moved verbatim out of systest/native.py."""

import os
import re
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from . import common, msvc
from .common import (EXAMPLES_DIR, SCRIPT_DIR, SYSTEM_TEST_DIR, TEXT_UTF8,
    _caged, _mem_capped, result_only, run_capped, t, timeout_note)
from .lang import (LANG_TEST_CASES, NEEDS_AF_UNIX, NEEDS_FFI, NEEDS_POSIX_LIBC,
    NEEDS_POSIX_LIBC_REASON, NEEDS_SQLITE3, SLOW_ROWS, _have_glib_dev,
    _have_gtk4_dev, _have_libpq)


# The codegen-parity suite compiles each example's `velo --emit-c` output with a
# tiny driver and asserts the compiled C prints the SAME scalar as the
# interpreter (`velo --quiet <example>`) — an end-to-end check that the C backend
# stays faithful to the VM over the real showcase programs. It needs
# a C compiler + the velo static libraries, passed from CMake as --cc / --include
# / --libs (';'-separated); absent them (or on Windows), the suite skips.
CODEGEN_DRIVER = SYSTEM_TEST_DIR / "codegen_driver.c"
CODEGEN_CFLAGS_FILE = (SYSTEM_TEST_DIR.parent.parent / "tools"
                       / "codegen_parity.cflags")


def _extern_link_libs(velo_bin, program):
    """`-l` flags the emitted C needs, from `velo --link-libs` (one per library
    ALIAS the program's `@extern` bindings name).

    Failure is SILENT and empty on purpose: a velo too old to know the flag, or
    a program the front end rejects, must not turn a compile step into a
    harness crash — the compile itself is the thing under test and will report
    the missing library far more legibly than a traceback here.
    """
    try:
        out = run_capped([str(velo_bin), "--link-libs", str(program)],
                             **TEXT_UTF8, timeout=t(30))
    except (OSError, subprocess.SubprocessError):
        return []
    if out.returncode != 0:
        return []
    return [ln.strip() for ln in out.stdout.splitlines() if ln.strip()]


def _extern_include_flags(velo_bin, program):
    """`-isystem` flags the emitted C needs, from `velo --include-flags` — the
    sibling of _extern_link_libs above, same silent-and-empty failure
    posture for the same reason (T-INCLUDE: without this the -l came
    for free but the -I did not, and a pq/GI example could never be
    wired into this suite)."""
    try:
        out = run_capped([str(velo_bin), "--include-flags",
                              str(program)],
                             **TEXT_UTF8, timeout=t(30))
    except (OSError, subprocess.SubprocessError):
        return []
    if out.returncode != 0:
        return []
    return [ln.strip() for ln in out.stdout.splitlines() if ln.strip()]


def _load_codegen_cflags():
    """Read tools/codegen_parity.cflags: one flag per line, `#` comments, blanks.

    Called LAZILY, from the parity suite only. At import time a missing file would
    SystemExit the whole runner — coupling the CLI/log/shell suites to a file only
    this one suite needs, and firing on Windows where the parity suite skips
    outright.

    Shared with tools/parity.sh and tools/parity-asan.sh so the hand tools and this
    suite cannot compile the emitted C differently. A MISSING file is fatal rather
    than defaulted: silently falling back to a bare `-std=c11` would make this
    suite quietly laxer than it looks, which is the exact failure the flags exist
    to prevent.
    """
    if not CODEGEN_CFLAGS_FILE.is_file():
        raise SystemExit(f"missing {CODEGEN_CFLAGS_FILE} "
                         "(the shared codegen-parity compile flags)")
    flags = []
    for line in CODEGEN_CFLAGS_FILE.read_text().splitlines():
        line = line.split("#", 1)[0].strip()
        if line:
            flags.extend(line.split())
    return flags





# Rows the codegen-parity loop does not run: each is a diagnostic fixture whose
# program is REFUSED by the checker (both backends share it), so there is no
# native program to compare. A new nonzero-exit row is a parity target unless
# it is named here with its reason.
_MODSCOPE_REFUSED = "refused by the checker (module-scope diagnostic fixture)"
NO_NATIVE_PARITY = {
    name: _MODSCOPE_REFUSED
    for name in (
        "lang_modscope_clash_seen", "lang_modscope_clash_third",
        "lang_modscope_clash_mid", "lang_modscope_clash_wild_alias",
        "lang_modscope_clash_alias", "lang_modscope_valparam_unbound",
        "lang_modscope_frozen_door", "lang_modscope_frozen_alias",
        "lang_modscope_frozen_dotted", "lang_modscope_frozen_dotted_as",
        "lang_modscope_frozen_dotted_mut", "lang_modscope_frozen_sum")
}
# Rows whose VM run prints no result (a fault or an error half is their whole
# output), so the per-example loop cannot compare them: each fixture is
# compared, stderr line and status, by the entry_err_cases block below. A row
# that prints no result and is not named here fails the loop (a test nothing
# compares is not coverage); a name here that entry_err_cases lacks fails that
# block.
COMPARED_AS_ENTRY_ERR = frozenset((
    "entry_fallible_error_str.velo", "entry_fallible_error_opaque.velo",
    "entry_fallible_str_faults.velo",
    "entry_fallible_ambient_value_error.velo",
    "entry_fallible_async_ioerror.velo", "entry_fallible_union_str.velo",
    "entry_fallible_union_opaque.velo", "entry_fallible_union_async.velo",
    "entry_fault_distinct.velo", "child_fault_quiet.velo"))
NO_NATIVE_PARITY["lang_syntax_error_diagnostic"] = (
    "refused by the parser (syntax-error diagnostic fixture)")
NO_NATIVE_PARITY["lang_staticmethod_private_struct"] = (
    "refused by the checker (a private struct's static method)")
NO_NATIVE_PARITY["lang_private_field_read"] = (
    "refused by the checker (a `_` field from another module)")
NO_NATIVE_PARITY["lang_private_field_write"] = (
    "refused by the checker (a `_` field from another module)")
NO_NATIVE_PARITY["lang_private_field_kwctor"] = (
    "refused by the checker (a `_` field from another module)")
NO_NATIVE_PARITY["lang_private_field_posctor"] = (
    "refused by the checker (a `_` field from another module)")
NO_NATIVE_PARITY["lang_private_field_pattern"] = (
    "refused by the checker (a `_` field from another module)")
NO_NATIVE_PARITY["lang_private_field_fncall"] = (
    "refused by the checker (a `_` field from another module)")
NO_NATIVE_PARITY["lang_private_field_index"] = (
    "refused by the checker (a `_` field from another module)")
NO_NATIVE_PARITY["lang_private_field_metafield"] = (
    "refused by the checker (a `_` field from another module)")
NO_NATIVE_PARITY["lang_private_field_generic"] = (
    "refused by the checker (a `_` field from another module)")
NO_NATIVE_PARITY["lang_private_field_fake_sim"] = (
    "refused by the checker (a `_` field from another module)")
NO_NATIVE_PARITY["lang_private_field_fake_os"] = (
    "refused by the checker (a `_` field from another module)")
NO_NATIVE_PARITY["lang_private_method_call"] = (
    "refused by the checker (a `_` method from another module)")
NO_NATIVE_PARITY["lang_private_method_property"] = (
    "refused by the checker (a `_` method from another module)")
NO_NATIVE_PARITY["lang_private_method_static"] = (
    "refused by the checker (a `_` method from another module)")
NO_NATIVE_PARITY["lang_private_method_generic"] = (
    "refused by the checker (a `_` method from another module)")
NO_NATIVE_PARITY["lang_private_method_enum"] = (
    "refused by the checker (a `_` method from another module)")
NO_NATIVE_PARITY["lang_private_method_slot"] = (
    "refused by the checker (a `_` method from another module)")
NO_NATIVE_PARITY["lang_private_method_proto_bypass"] = (
    "refused by the checker (a `_` method from another module)")
NO_NATIVE_PARITY["lang_private_method_proto_param"] = (
    "refused by the checker (a `_` method from another module)")
NO_NATIVE_PARITY["lang_pkgdemo_local_head"] = (
    "refused by the checker (a local hides a package head)")
NO_NATIVE_PARITY["lang_pkgdemo_alias_head"] = (
    "refused by the loader (a qualifier bound to two modules)")

# Rows whose emitted C includes <cuda.h>/<nvrtc.h> and links -lcuda -lnvrtc:
# without the CUDA toolkit (CMake VELO_HAVE_CUDA=0: macOS, a CUDA-less Linux
# box) no native build exists, so the row runs native parity only where CMake
# found CUDA. The VM's clean no-GPU skip stays pinned by the lang row itself.
NATIVE_NEEDS_CUDA = {"lang_example_cuda_hello_no_gpu"}
# The same for <CL/cl.h> and -lOpenCL (CMake VELO_HAVE_OPENCL, gitea #1698).
NATIVE_NEEDS_OPENCL = {"lang_example_opencl_hello_no_gpu"}

# The Metal example's no-device twin (lang.py's NEEDS_NO_METAL): on macOS it
# would reach the GPU outside the `gpu` resource lock; tools/metal_gate.sh
# runs it there.
NATIVE_NEEDS_NO_METAL = {"lang_example_metal_hello_no_gpu"}

# Output lines that legitimately differ between two runs of one program: the
# VM and the compiled run start a second apart, so a wall-clock HTTP Date
# header races. Masked on both sides, per row.
_VOLATILE_LINES = {
    "lang_example_http_response": re.compile(r"^Date: .*$", re.M),
}


def _mask_volatile(name, text):
    pat = _VOLATILE_LINES.get(name)
    return pat.sub("Date: <masked>", text) if pat else text


def _parity_tool():
    """The argv prefix of the parity hand tool this host runs: tools/parity.sh,
    or on an MSVC build its Python twin tools/parity.py (the same report lines
    and exit codes), which takes this run's compiler settings through
    msvc.export_env."""
    tools = SYSTEM_TEST_DIR.parent.parent / "tools"
    if msvc.enabled():
        return [sys.executable, str(tools / "parity.py")]
    return [str(tools / "parity.sh")]


def run_codegen_parity_tests(binary_path, cc, include, libs, have_ffi=True,
                             have_sqlite3=True):
    """Compile each example's generated C and match its output to the VM.

    KNOWN GAP, stated where a reader of this suite will meet it: the compile line
    below carries no sanitizer, so a LEAK or USE-AFTER-FREE in the emitted C
    cannot fail this suite -- such a program computes the right answer and passes.
    Backlog #60 slice 3 shipped two such defects past a fully green ladder (a
    leaked by-ref param region, and an adoption pool freed before the copy that
    read it); both were found by running the emitted C under ASan BY HAND.

    Closing it needs a second, INSTRUMENTED set of velo static libs -- measured:
    ASan-linking only the generated C against the normal libs does not report
    leaks originating inside them -- so it is a build-configuration change, not a
    flag here. It is cheap, though: the recipe (a `-fsanitize=address` build dir,
    linked against build-asan/src/libvelo_*.a) is written out in the #60 slice 3
    notes in docs/backlog-done.md. Until it is a ctest variant: a change that widens the
    native async gate must be hand-ASan'd over the shapes it newly admits.
    """
    win_msvc = msvc.enabled()
    if ((common.TARGET_WINDOWS and not win_msvc) or not cc or not include
            or not libs):
        print("\n⏭️  Skipping codegen-parity tests "
              "(needs a C compiler + velo libs from CMake: a POSIX or an "
              "MSVC build).")
        return 0
    menv = None
    if win_msvc:
        menv = msvc.environment()
        if menv is None:
            print("\n⏭️  Skipping codegen-parity tests (no MSVC compiler: "
                  "set VELO_CC, CC or VELO_VCVARS, or run from a Developer "
                  "prompt).")
            return 0
        msvc.cage_this_process()

    binary_path = str(Path(binary_path).resolve())
    lib_files = [p for p in libs.split(";") if p]
    driver = CODEGEN_DRIVER.read_text()
    codegen_cflags = [] if win_msvc else _load_codegen_cflags()
    passed = tested = skipped = failed = 0
    known = {c[0] for c in LANG_TEST_CASES}
    stale = sorted((set(NO_NATIVE_PARITY) | NATIVE_NEEDS_CUDA
                    | NATIVE_NEEDS_NO_METAL | NATIVE_NEEDS_OPENCL) - known)
    if stale:
        print(f"❌ FAIL: NO_NATIVE_PARITY, NATIVE_NEEDS_CUDA, "
              f"NATIVE_NEEDS_NO_METAL or NATIVE_NEEDS_OPENCL names no lang "
              f"row: {stale}")
        return 1

    print(f"\n🔧 Running codegen-parity tests over "
          f"{len(LANG_TEST_CASES)} examples.\n")

    binary_path = str(Path(binary_path).resolve())

    def one_case(case):
        """One example: (outcome, tested, text printed in table order)."""
        outcome, tested, buf = "pass", False, []

        def say(msg="", end="\n"):
            buf.append(msg + end)
        name, lang_file, base_dir = case[0], case[1], case[2]
        src = str(base_dir / lang_file)
        stdin_text = case[6] if len(case) > 6 else None  # optional piped stdin
        temp_cwd = case[7] if len(case) > 7 else False   # run in a scratch dir

        # A stdin row feeds its text to both runs, each through its own
        # temp file (run_capped's input=), so neither shares a descriptor. A
        # temp_cwd case (one whose scratch file lives in the cwd, e.g.
        # write_file) IS a self-contained parity target: both sides in it.
        # (Socket cases are NOT a reason to skip on Windows any more, gitea #129;
        # the temp_cwd skip below is about the compiled binary's scratch cwd.)
        # A NEEDS_FFI case has no VM side to compare against on this build.
        # A case with a nonzero expected exit is an ordinary parity target (its
        # main returns a nonzero int); excluded are the rows named in
        # NO_NATIVE_PARITY (diagnostic fixtures that deliberately do not
        # compile) and, on a build without the CUDA toolkit (OpenCL), the
        # NATIVE_NEEDS_CUDA (NATIVE_NEEDS_OPENCL) rows.
        if ((temp_cwd and common.TARGET_WINDOWS and not win_msvc)
                or name in NO_NATIVE_PARITY
                or (name in NEEDS_AF_UNIX and common.TARGET_WINDOWS)
                or (name in NATIVE_NEEDS_CUDA and not common.HAVE_CUDA)
                or (name in NATIVE_NEEDS_NO_METAL and common.HOST_MACOS)
                or (name in NATIVE_NEEDS_OPENCL and not common.HAVE_OPENCL)
                or (name in NEEDS_FFI and not have_ffi)
                or (name in NEEDS_SQLITE3 and not have_sqlite3)):
            outcome = "skip"
            return outcome, tested, "".join(buf)

        run_dir = common.mkdtemp() if temp_cwd else None
        try:

            # 1. Emit C. Every example lowers today, so a refusal is a REGRESSION —
            #    fail, loudly: a skip would move N refused examples from `passed` to
            #    `skipped` and still report "0 failed". If an example ever genuinely cannot lower, name it in
            #    NO_NATIVE_PARITY rather than restoring a blanket skip.
            emit = run_capped([binary_path, "--emit-c", src],
                                  **TEXT_UTF8, timeout=t(15))
            if emit.returncode != 0:
                say(f"❌ FAIL: {name} — the C backend refused to emit\n"
                      f"   {emit.stderr.strip()[:300]}")
                outcome = "fail"
                return outcome, tested, "".join(buf)

            # 2. Reference: the interpreter's scalar output, via --print-result
            #    (the default does not print it, and the exit
            #    status is main's own masked result rather than always 0 on
            #    success — so a nonzero `ref.returncode` does not mean "the
            #    interpreter errored", it may just mean main returned a nonzero
            #    int/bool). Whether the interpreter reached its result-print
            #    step at all is what "errored" actually means here, and that is
            #    exactly what an EMPTY (post-log-filtering) stdout tells us: a
            #    compile/runtime fault reports to stderr and returns before ever
            #    printing, while --print-result always writes a line (even
            #    "None") once VELO_SUCCESS is reached.
            # The VM reference run takes the lang group's budget for a slow row
            # (one table, lang.SLOW_ROWS), so the two groups never disagree.
            ref = run_capped([binary_path, "--quiet", "--print-result", src],
                                 input=stdin_text, cwd=run_dir, **TEXT_UTF8,
                                 timeout=t(max(15, SLOW_ROWS.get(name, 15))))
            if not result_only(ref.stdout):
                outcome = "skip"
                if lang_file not in COMPARED_AS_ENTRY_ERR:
                    say(f"❌ FAIL: {name}: the VM printed no result and the "
                        "row is compared nowhere (add its fixture to "
                        "entry_err_cases and COMPARED_AS_ENTRY_ERR)")
                    outcome = "fail"
                elif common.SMOKE_CASES is not None:
                    # A listed row must be one the table compares.
                    say(f"❌ smoke: {name}: the VM printed no result to "
                        "compare: list another row")
                    outcome = "fail"
                return outcome, tested, "".join(buf)

            tested = True
            say(f"🏃 [{name}] ", end="")
            with tempfile.TemporaryDirectory() as tmp:
                cfile = Path(tmp) / "prog.c"
                cfile.write_text(emit.stdout + "\n" + driver, encoding="utf-8")
                exe = Path(tmp) / ("prog.exe" if win_msvc else "prog")
                # (no -fwrapv since gitea #789: emitted C wraps through int_ops.h)
                # -pedantic-errors: the emitted C is compiled by whatever compiler
                # the user brings, so it must be ISO C11, not GNU C11. This is the
                # WIDER of the two generated-C corpora (every example, the code a
                # user actually copies from) — an empty-member struct reached a user
                # from exactly here. A GNU extension now fails this suite instead.
                #
                # The compile flags are SINGLE-SOURCED in tools/codegen_parity.cflags,
                # which tools/parity.sh and tools/parity-asan.sh read too. That file
                # carries the reasoning: why the emitted C must be ISO C11, why every
                # -Wall/-Wextra class is fatal here, and the measured reason each of
                # the five demoted classes is not a signal about the emitter.
                #
                # It is one file because two copies drift, and drift is nasty in both
                # directions: a hand tool LAXER than this suite "verifies" what the
                # suite rejects, and one STRICTER sends you chasing phantoms.
                # The libraries THIS program's `@extern` bindings need, asked of
                # the program itself: the emitted C includes each header and calls
                # the symbol directly, leaving the library to the linker. Derived
                # rather than listed here for the same reason the flags above are
                # single-sourced — a list here and another in tools/parity.sh would
                # drift, and the laxer of the two would "verify" what the other
                # rejects.
                extra_libs = _extern_link_libs(binary_path, src)
                extra_inc = _extern_include_flags(binary_path, src)
                if win_msvc:
                    # The Job object around this process is the cage.
                    compile_cmd = msvc.compile_cmd(cfile, exe, include,
                                                   lib_files,
                                                   extra_libs, extra_inc)
                    comp = run_capped(compile_cmd, cwd=tmp, env=menv,
                                      **TEXT_UTF8, timeout=t(120))
                else:
                    compile_cmd = ([cc] + codegen_cflags
                                   + ["-I", include] + extra_inc + [str(cfile)]
                                   + lib_files
                                   + ["-lm", "-lpthread"] + extra_libs
                                   + ["-o", str(exe)])
                    # Capped like the run below: a pathological generated TU can
                    # balloon the compiler, and nothing else here bounds it.
                    comp = run_capped(_caged(compile_cmd), **TEXT_UTF8,
                                      timeout=t(60), **_mem_capped())
                if comp.returncode != 0:
                    say("❌ FAIL (generated C did not compile)")
                    # cl writes its diagnostics to stdout.
                    say((comp.stdout + comp.stderr).strip()[:800])
                    outcome = "fail"
                    return outcome, tested, "".join(buf)
                try:
                    got = run_capped(_caged([str(exe)]), input=stdin_text,
                                         cwd=run_dir, env=menv, **TEXT_UTF8,
                                         timeout=t(15), **_mem_capped())
                except subprocess.TimeoutExpired:
                    say(f"❌ FAIL (compiled program {timeout_note(15)})")
                    outcome = "fail"
                    return outcome, tested, "".join(buf)
                want_out = _mask_volatile(name, result_only(ref.stdout))
                got_out = _mask_volatile(name, result_only(got.stdout))
                if got_out != want_out:
                    say("❌ FAIL")
                    say(f"   -> interpreter: {want_out!r}  "
                        f"compiled C: {got_out!r}")
                    if got.stderr.strip():
                        say(f"   -> stderr: {got.stderr.strip()[:200]}")
                    outcome = "fail"
                elif got.returncode != ref.returncode:
                    # Right answer, but the exit codes disagree. The exit
                    # status is main's own masked result on BOTH sides (this
                    # driver mirrors main.c's derivation), so the compiled
                    # side faulted AFTER printing it (e.g. a double-free).
                    say(f"❌ FAIL (correct output {want_out!r} but exit "
                        f"{got.returncode} != interpreter's {ref.returncode})")
                    if got.stderr.strip():
                        say(f"   -> stderr: {got.stderr.strip()[:200]}")
                    outcome = "fail"
                else:
                    say(f"✅ PASS ({want_out})")
        finally:
            if run_dir:
                shutil.rmtree(run_dir, ignore_errors=True)
        return outcome, tested, "".join(buf)

    # Independent cases (own temp dirs, unique ports): the group holds two
    # CTest processors, so two run at once. VELO_PARITY_JOBS=1: one at a time.
    jobs = max(1, int(os.environ.get("VELO_PARITY_JOBS") or 2))
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        for outcome, was_tested, text in pool.map(
                one_case, common.smoke_rows(LANG_TEST_CASES)):
            print(text, end="", flush=True)
            tested += was_tested
            passed += outcome == "pass"
            failed += outcome == "fail"
            skipped += outcome == "skip"
    if common.SMOKE_CASES is not None:
        for name in sorted(common.SMOKE_CASES & set(NO_NATIVE_PARITY)):
            print(f"❌ smoke: {name} is in NO_NATIVE_PARITY: list another row")
            failed += 1
        # The smoke tier runs the listed table rows only; the fixtures below
        # (argument lines, exact stderr, ...) run with the whole group.
        print(f"\nsmoke: {tested} table row(s) tested, {failed} failed; "
              "the fixtures after the table run in the whole group only")
        return 1 if failed else 0

    # ARGUMENT-LINE parity (EMB5). The one property in this suite that no
    # argless run can reach: `main(args: str)` and `sys.args()` read a
    # recording each side builds ITSELF — the VM's driver from what follows
    # the script, the emitted binary's from what follows argv[0] — so only a
    # run with actual arguments can show the two agreeing. VELO_PARITY_ARGS
    # feeds both sides identically (tools/parity.sh; parity-asan.sh takes the
    # same variable, so a hand ASan run checks the same program).
    #
    # It is also THE ONLY PIN ON tests/system/codegen_driver.c's
    # velo_os_set_args CALL, which is not decoration: the driver did not make
    # it until EMB5, so every natively compiled program read `sys.args()` as
    # EMPTY while the VM read the real arguments — documented as working in
    # velo/os_env.h and invisible to every other gate here, because they all
    # run argless and empty-equals-empty passes.
    #
    # The fixture is the INTEGRATION test's module fixture, not a copy: one
    # source, so the module arm and the program arm cannot drift into testing
    # different programs. Unconditional (no FFI needed — it imports nothing),
    # and the `both ''` guard applies for the same reason it does below.
    # TWO fixtures, and the second is not a variation on the first — it pins a
    # different FAILURE MODE. `vargs.velo` reads the line, so it catches a wrong
    # value; `argline_unused.velo` never reads it, so it catches a unit that
    # does not COMPILE — `-Wall -Wextra -Werror` from
    # tools/codegen_parity.cflags is what makes an unused variable fatal.
    # THIS PATH WAS ONCE THE ONLY ONE THAT COULD SEE IT: `assert_codegen` built
    # with `-std=c11 -pedantic-errors` alone, and MEASURED then, removing the
    # emitter's `(void)` guard left a lang case pinned the other way PASSING
    # while parity.sh returned exit 4. Since H1 the unit harness reads the same
    # flags file and the plant fails there too, so these rows are a second net
    # over a different corpus rather than the sole one. `expect` is the
    # substring that makes each row non-vacuous.
    argline_cases = [
        (SYSTEM_TEST_DIR.parent / "integration" / "emit_module" / "vargs.velo",
         "[alpha beta]"),
        (SYSTEM_TEST_DIR / "argline_unused.velo", "7"),
        # main(args: List[str]) (gitea #125): argv as a LIST rather than one
        # joined line — a SEPARATE emitter path from EMB5's `args: str` above
        # (codegen.c's entry_args_is_list arm), built from the SAME recorded
        # argv. "alpha" alone proves the real words reached the comparison;
        # the join/off-by-one this fixture actually guards is print(len(args))
        # (a 2, not the 1 an argv[0]-inclusive slice would give).
        (EXAMPLES_DIR / "args_echo.velo", "alpha"),
    ]
    print(f"\n🔧 Argument-line parity ({len(argline_cases)} fixtures, "
          "VELO_PARITY_ARGS).\n")
    argline_env = msvc.export_env(menv or os.environ)
    argline_env["VELO_BIN"] = binary_path
    argline_env["VELO_PARITY_ARGS"] = "alpha beta"
    for argline_fx, expect in argline_cases:
        print(f"🏃 [parity_argline_{argline_fx.stem}] ", end="")
        try:
            ar = run_capped(_parity_tool() + [str(argline_fx)],
                                **TEXT_UTF8, timeout=t(180),
                                env=argline_env)
            aout = ar.stdout + ar.stderr
        except subprocess.TimeoutExpired:
            aout = ""
            ar = None
        if ar is None:
            print(f"❌ FAIL (parity.sh {timeout_note(180)})")
            failed += 1
        elif ar.returncode != 0 or "PARITY ok" not in aout:
            # rc=4 here is the unused-variable class: the generated C did not
            # compile, which `--emit-c`'s own exit status cannot report.
            print(f"❌ FAIL (rc={ar.returncode})")
            print(aout.strip()[:400])
            failed += 1
        elif "both ''" in aout or expect not in aout:
            # A vacuous agreement, and BOTH shapes of it: two empty outputs, or
            # two runs that agreed on an answer neither actually produced.
            print("❌ FAIL (vacuous: the expected output reached neither side)")
            print(aout.strip()[:400])
            failed += 1
        else:
            print("✅ PASS")
            passed += 1

    # `classifier_train.velo` (gitea #109, classifier epic slice C18) needs
    # its OWN `VELO_PARITY_ARGS` (a corpus PATH, not the shared "alpha
    # beta" every other argline_cases row uses above), and a real
    # `--out <path>` so a training run's own file write does not collide
    # across the two sides parity.sh runs independently — so it is a
    # second, small loop rather than a third argline_cases tuple. The
    # corpus is an ABSOLUTE path (parity.sh's own compile/run step runs
    # from a scratch directory, so a relative "examples/data/..." would
    # not resolve there — probed directly, the failure is a silent
    # `both` IoError agreement, exactly the vacuous-parity class the
    # `expect` check above exists to catch).
    print("\n🔧 classifier_train.velo argument-line parity "
          "(VELO_PARITY_ARGS).\n")
    classifier_corpus = str((EXAMPLES_DIR / "data" / "sms_sample.tsv")
                            .resolve())
    classifier_tmpdir = common.mkdtemp()
    try:
        classifier_out = os.path.join(classifier_tmpdir, "spam.safetensors")
        classifier_env = msvc.export_env(menv or os.environ)
        classifier_env["VELO_BIN"] = binary_path
        classifier_env["VELO_PARITY_ARGS"] = (
            f"{classifier_corpus} --out {classifier_out} --seed 7")
        print("🏃 [parity_argline_classifier_train] ", end="")
        try:
            cr = run_capped(
                _parity_tool() + [str(EXAMPLES_DIR
                                      / "classifier_train.velo")],
                **TEXT_UTF8, timeout=t(180),
                env=classifier_env)
            cout = cr.stdout + cr.stderr
        except subprocess.TimeoutExpired:
            cout = ""
            cr = None
        if cr is None:
            print(f"❌ FAIL (parity.sh {timeout_note(180)})")
            failed += 1
        elif cr.returncode != 0 or "PARITY ok" not in cout:
            print(f"❌ FAIL (rc={cr.returncode})")
            print(cout.strip()[:400])
            failed += 1
        elif "both ''" in cout or "vocabulary: 207 terms" not in cout:
            print("❌ FAIL (vacuous: the expected output reached neither "
                  "side)")
            print(cout.strip()[:400])
            failed += 1
        else:
            print("✅ PASS")
            passed += 1
    finally:
        shutil.rmtree(classifier_tmpdir, ignore_errors=True)

    # ENTRY ERROR-HALF RENDER, EXACT STDERR, BOTH BACKENDS (gitea #125). The
    # ONE property no `assert_codegen` case or the argline_cases loop above
    # can see: BOTH backends must print the SAME stderr LINE for `main`
    # returning its error half, byte for byte. `assert_codegen` never
    # inspects stderr text (it agrees on rc/stdout only), and parity.sh's own
    # comment says its "comparison is still stdout-only" — so this compiles
    # and runs each fixture NATIVELY here (the same recipe the per-example
    # loop above uses) and compares its stderr against the VM's AND against
    # the expected literal line, so a driver that agreed with itself on the
    # WRONG text still fails. Their VM run prints no result line, so the
    # ordinary per-example loop above skips them ("no VM result") and
    # only this block compares stderr — the VM side
    # of "does this rc/pattern happen at all" is separately pinned by the
    # lang_example_entry_fallible_* / lang_example_entry_fault_distinct rows
    # in LANG_TEST_CASES (run_lang_tests); this block is the CROSS-BACKEND
    # exactness half those rows cannot give by themselves. Also the only
    # place that RUNS the codegen_parity_asan gate's own fixture set through
    # a plain build — the leak this block's third fixture pins is invisible
    # without ASan, but the WRONG-TEXT half of that same bug is not.
    entry_err_cases = [
        (SYSTEM_TEST_DIR, "entry_fallible_error_str.velo",
         "velo: error: FallibleErr: custom: boom\n"),
        (SYSTEM_TEST_DIR, "entry_fallible_error_opaque.velo",
         "velo: error: #FallibleErr2\n"),
        # A `__str__` that ITSELF FAULTS while rendering (review Blocker):
        # both backends must DEGRADE to the opaque form rather than (native's
        # own bug) reporting the generic fault text AND leaking the
        # already-`malloc`'d `velo__err_msg` — this loop's compile+run also
        # exercises that leak under a plain (non-ASan) build; the dedicated
        # ASan gate (codegen_parity_asan) is what actually catches it. An
        # EXAMPLE, not a tests/system/ fixture like its two siblings above
        # — see its own docstring for why (codegen_parity_asan globs
        # examples/ only).
        (EXAMPLES_DIR, "entry_fallible_str_faults.velo",
         "velo: error: #FallibleStrFaultsErr\n"),
        # An ASYNC fallible main (gitea #466) — it parks before failing, so
        # it lowers through emit_native_async_run, whose terminate now
        # renders the error half exactly as the sync main's does.
        (SYSTEM_TEST_DIR, "entry_fallible_ambient_value_error.velo",
         "velo: error: ValueError: abc\n"),
        (SYSTEM_TEST_DIR, "entry_fallible_async_ioerror.velo",
         "velo: error: IoError: cg466_missing_dir/missing.txt\n"),
        # A main whose error half is a UNION of error structs (gitea #1843):
        # the driver names the runtime variant by the error cell's tag.
        (SYSTEM_TEST_DIR, "entry_fallible_union_str.velo",
         "velo: error: UnionStrErr: union: boom\n"),
        (SYSTEM_TEST_DIR, "entry_fallible_union_opaque.velo",
         "velo: error: #UnionOpaqueErr2\n"),
        (SYSTEM_TEST_DIR, "entry_fallible_union_async.velo",
         "velo: error: IoError: cg1843_missing_dir/missing.txt\n"),
        # A FAULT inside a fallible main (an out-of-range index): the fault
        # wording, never the `velo: error:` line of a returned error half, on
        # both backends.
        (SYSTEM_TEST_DIR, "entry_fault_distinct.velo",
         f"velo: {SYSTEM_TEST_DIR / 'entry_fault_distinct.velo'}:28:5: "
         "runtime error: index out of range\n"),
        # A spawned child that faults, joined at its Domain's end (gitea
        # #590 + #586): stderr is EXACTLY the one fault line on both backends
        # -- no engine log line beside it -- and that line names the child,
        # its spawn line and why. The path is the one both sides were given.
        (SYSTEM_TEST_DIR, "child_fault_quiet.velo",
         f"velo: {SYSTEM_TEST_DIR / 'child_fault_quiet.velo'}:21:5: runtime "
         "error: a spawned task failed: child (spawned at line 22): "
         "division by zero\n"),
        # A repeat past the length cap, in a program with no fallible task:
        # the out-of-memory fault names its statement on both backends.
        (SYSTEM_TEST_DIR, "repeat_oom_list.velo",
         f"velo: {SYSTEM_TEST_DIR / 'repeat_oom_list.velo'}:9:5: runtime "
         "error: out of memory\n"),
        (SYSTEM_TEST_DIR, "repeat_oom_str.velo",
         f"velo: {SYSTEM_TEST_DIR / 'repeat_oom_str.velo'}:9:5: runtime "
         "error: out of memory\n"),
        # A pad width past the length cap, in a program with no fallible
        # task: the out-of-memory fault names its statement on both backends.
        (SYSTEM_TEST_DIR, "pad_oom_zfill.velo",
         f"velo: {SYSTEM_TEST_DIR / 'pad_oom_zfill.velo'}:9:5: runtime "
         "error: out of memory\n"),
        (SYSTEM_TEST_DIR, "pad_oom_ljust.velo",
         f"velo: {SYSTEM_TEST_DIR / 'pad_oom_ljust.velo'}:9:5: runtime "
         "error: out of memory\n"),
        # exit(code) from a Domain child: no stderr line at all, the process
        # status is the code, and the cleanup output is identical on both.
        (SYSTEM_TEST_DIR, "exit_cleanup.velo", "", 7),
        # ...two Domains down, and through an isolate=True scope: nothing is
        # reported, nothing runs past the block.
        (SYSTEM_TEST_DIR, "exit_nested.velo", "", 31),
        (SYSTEM_TEST_DIR, "exit_isolate.velo", "", 3),
        # `logging` records (gitea #1452): one C renderer on both backends,
        # so the lines are pinned absolutely, and the VM's `--quiet` (a
        # runtime log level) leaves them alone.
        (SYSTEM_TEST_DIR, "logging_stderr.velo",
         "WARNING:root:default format\nDEBUG [svc] x=2\nERROR [svc] bad\n", 0),
    ]
    missing = sorted(COMPARED_AS_ENTRY_ERR
                     - {c[1] for c in entry_err_cases})
    if missing:
        print(f"❌ FAIL: COMPARED_AS_ENTRY_ERR names fixtures that "
              f"entry_err_cases lacks: {missing}")
        failed += 1
    print(f"\n🔧 Entry error-half stderr parity ({len(entry_err_cases)} "
          "fixtures).\n")
    for fx_dir, fx_name, expect_line, *want_rc in entry_err_cases:
        want_rc = want_rc[0] if want_rc else 1
        fx = fx_dir / fx_name
        print(f"🏃 [entry_err_{fx.stem}] ", end="")
        vm = run_capped([binary_path, "--quiet", str(fx)],
                            **TEXT_UTF8, timeout=t(15))
        emit = run_capped([binary_path, "--emit-c", str(fx)],
                              **TEXT_UTF8, timeout=t(15))
        if emit.returncode != 0:
            print("❌ FAIL (the C backend refused to emit)")
            print(emit.stderr.strip()[:300])
            failed += 1
            continue
        with tempfile.TemporaryDirectory() as tmp:
            cfile = Path(tmp) / "prog.c"
            cfile.write_text(emit.stdout + "\n" + driver, encoding="utf-8")
            exe = Path(tmp) / ("prog.exe" if win_msvc else "prog")
            # -O2 on purpose (gitea #518): -Wmaybe-uninitialized only fires
            # with the optimiser's flow analysis, and the terminate-label
            # render reading jumped-over locals went unseen at -O0 for a
            # release. The parity cflags carry no -O level.
            if win_msvc:
                comp = run_capped(
                    msvc.compile_cmd(cfile, exe, include, lib_files,
                                     _extern_link_libs(binary_path, fx),
                                     opt="/O2"),
                    cwd=tmp, env=menv, **TEXT_UTF8, timeout=t(120))
            else:
                compile_cmd = ([cc] + codegen_cflags
                               + ["-O2", "-I", include]
                               + [str(cfile)] + lib_files
                               + ["-lm", "-lpthread"] + ["-o", str(exe)])
                comp = run_capped(_caged(compile_cmd), **TEXT_UTF8,
                                  timeout=t(60), **_mem_capped())
            if comp.returncode != 0:
                print("❌ FAIL (generated C did not compile)")
                print((comp.stdout + comp.stderr).strip()[:400])
                failed += 1
                continue
            native = run_capped(_caged([str(exe)]), env=menv, **TEXT_UTF8,
                                timeout=t(15), **_mem_capped())
        if vm.returncode != want_rc or native.returncode != want_rc:
            print(f"❌ FAIL (expected rc={want_rc} both sides, got "
                  f"vm={vm.returncode} native={native.returncode})")
            failed += 1
        elif vm.stdout != native.stdout:
            print("❌ FAIL (stdout differs between the backends)")
            print(f"   -> vm:       {vm.stdout!r}")
            print(f"   -> native:   {native.stdout!r}")
            failed += 1
        elif vm.stderr != expect_line or native.stderr != expect_line:
            print("❌ FAIL (stderr does not match the expected line on "
                  "both backends)")
            print(f"   -> expected: {expect_line!r}")
            print(f"   -> vm:       {vm.stderr!r}")
            print(f"   -> native:   {native.stderr!r}")
            failed += 1
        else:
            print("✅ PASS")
            passed += 1

    # Runaway recursion (gitea #1319): the VM faults at its frame budget,
    # native code below the stack floor, through the recursion guard's fatal
    # form (an infallible program) and its latching form. tools/parity.sh
    # compiles and runs the native side through the real driver and compares
    # stdout, status and the fault line; the run's slice-overrun warning
    # keeps this off the exact-stderr list above.
    depth_env = msvc.export_env(menv or os.environ)
    depth_env["VELO_BIN"] = binary_path
    for fx in ("call_depth_fatal.velo", "call_depth_fallible.velo"):
        print(f"🏃 [parity_{Path(fx).stem}] ", end="")
        try:
            pr = run_capped(_parity_tool() + [str(SYSTEM_TEST_DIR / fx)],
                            **TEXT_UTF8, timeout=t(180), env=depth_env)
        except subprocess.TimeoutExpired:
            print(f"❌ FAIL (parity.sh {timeout_note(180)})")
            failed += 1
            continue
        out = pr.stdout + pr.stderr
        if (pr.returncode != 0 or "PARITY ok" not in out
                or "both 'start', rc=1" not in out):
            print(f"❌ FAIL (rc={pr.returncode})")
            print(out.strip()[:400])
            failed += 1
        else:
            print("✅ PASS")
            passed += 1

    # An imported default that faults (gitea #1468): the default runs as part
    # of the CALLING statement, so both backends name that statement in the
    # caller's file. parity.sh proves the two lines agree; the VM's own line
    # pins which one they agree on.
    fault_dir = SYSTEM_TEST_DIR / "fixtures" / "default_fault"
    for fx in ("param_default.velo", "field_default.velo"):
        print(f"🏃 [parity_default_fault_{Path(fx).stem}] ", end="")
        prog = fault_dir / fx
        try:
            pr = run_capped(_parity_tool() + [str(prog)], **TEXT_UTF8,
                            timeout=t(180), env=depth_env)
            vm = run_capped([binary_path, "--quiet", str(prog)], **TEXT_UTF8,
                            timeout=t(60))
        except subprocess.TimeoutExpired:
            print(f"❌ FAIL (timed out, {timeout_note(180)})")
            failed += 1
            continue
        out = pr.stdout + pr.stderr
        want = f"velo: {prog}:12:5: runtime error: division by zero"
        if (pr.returncode != 0 or "PARITY ok" not in out
                or "both 'start', rc=1" not in out):
            print(f"❌ FAIL (rc={pr.returncode})")
            print(out.strip()[:400])
            failed += 1
        elif vm.stderr.strip() != want:
            print("❌ FAIL (the fault line does not name the caller)")
            print(f"   -> expected: {want!r}")
            print(f"   -> vm:       {vm.stderr.strip()!r}")
            failed += 1
        else:
            print("✅ PASS")
            passed += 1

    # RUNTIME-EXTERN parity (review SF3: nothing above RUNS a complex
    # dispatch — the fixtures need `--extern-schedulers` on the VM side
    # and VELO_EXTERN_SCHEDULERS in the native binary's environment,
    # which the plain loop cannot pass, so they fall out as `ref rc!=0
    # -> skipped`). tools/parity.sh IS the harness (one compile-flag
    # source, independent stdin, timeout-is-a-5): invoke it with the env
    # both sides need and this runner's binary via VELO_BIN. The
    # vacuous-pass guard is MEASURED, not hypothetical: without the env
    # var both sides fail identically and parity.sh reports
    # `PARITY ok (both '', rc=1)` — an empty agreement certifies only
    # that the plumbing broke symmetrically, so `both ''` fails here.
    if have_ffi:
        rt_cases = ["extern_complex_dispatch.velo",
                    "extern_complex_handle.velo",
                    "extern_complex_uncalled.velo",
                    "extern_noreturn_mainloop.velo",
                    # The pre-dispatch guard's pin (review Blocker): the
                    # budget is burnt BEFORE the dispatch, and putchar
                    # makes a missed guard VISIBLE — before it, the
                    # native side posted the job and the X printed
                    # natively only (parity exit 5).
                    "extern_complex_deadline_sidefx.velo",
                    # S7b-3: the str-arg round trip, and the child-cancel
                    # edge now running NATIVELY too (system's str arg was
                    # the decline that kept it VM-only).
                    "extern_complex_str_arg.velo",
                    "extern_complex_child_cancel.velo",
                    # T-BOOL: a dispatched bool result crosses as an
                    # 8-byte raw payload read width-agnostically (the
                    # ONE normalization point) — the naive sizeof-bool
                    # read dropped it (False where the VM said True,
                    # parity exit 5).
                    "extern_complex_bool.velo",
                    # T-BOOL review Blocker: bool + Out[T] — the
                    # velo-facing call returns the derived tuple, and
                    # the (call != 0) wrap on it was uncompilable C
                    # behind a green --emit-c (the gboolean rider's
                    # exact shape).
                    "extern_bool_out.velo",
                    # GIR1: a bare `-> None` complex call lowers as
                    # dispatch + await-DISCARD, at the task top level
                    # AND inside a Domain body — the g_main_loop_run
                    # shape (the named customer; the native live GI
                    # loop ran clean under ASan the moment this landed).
                    "extern_complex_none.velo",
                    # GI slice 6a review Blocker 1: the str VIEW accessor
                    # must COPY at the read — an aliasing accessor prints
                    # the SECOND getpwuid lookup's name (the static
                    # buffer was overwritten) natively while the VM
                    # prints "root": parity exit 5. Overwrite teeth need
                    # no sanitizer, which is why this lives here and not
                    # only under the ASan glob.
                    "extern_view_copy.velo",
                    # CPLX-CALLEE-HANDLES: a VELO callee that takes AND
                    # returns an @extern handle. The handle makes two
                    # crossings the VM never makes (the spawn pack, the
                    # future's raw fulfil), so only a RUN can say it is
                    # still the same live FILE* — `wrote=4` is that
                    # assertion, and a decline here is parity.sh exit 3
                    # (this leg is also the lowering pin's teeth).
                    # BOTH positions, because they are two emitters
                    # reading one predicate: the task top level and a
                    # Domain body's immediate level.
                    "extern_complex_callee_handle.velo",
                    "extern_complex_callee_domain.velo",
                    # gitea #90 part 1: the struct-RESULT twin of the
                    # handle row above. --emit-c --check is -fsyntax-only
                    # (main.c) and the "_runs" row is VM-only, so only
                    # this leg actually COMPILES AND RUNS the native side
                    # and diffs it against the VM — which is where a
                    # short or aliasing struct copy becomes a DIVERGE
                    # rather than a plausible number.
                    "extern_complex_callee_native_ret.velo",
                    # gitea #90 part 2: the ARGUMENT twin. Same argument
                    # as its sibling — only this leg compiles AND runs
                    # the native side and diffs it against the VM, which
                    # is where a struct argument copied at the wrong time
                    # (or aliased instead of copied) becomes a DIVERGE.
                    "extern_complex_callee_native_arg.velo",
                    # CPLX-LOOP-ROOT: the container positions — while
                    # drain, Domain while, if/match/coop branches, range
                    # for with a computed stop. Compiled AND run, diffed
                    # against the VM; the ABSOLUTE sums live in the diag
                    # rows above.
                    "extern_complex_callee_loop.velo",
                    "extern_complex_callee_loop_domain.velo",
                    "extern_complex_callee_branch.velo",
                    "extern_complex_callee_for.velo",
                    # scheduler-scale Slice A (review Should-fix): the
                    # divergence DEC-CX-3 exists to close is native-vs-VM,
                    # and `--emit-c --check` is -fsyntax-only (main.c) —
                    # it never RUNS the native binary, so only this leg
                    # actually exercises the exact disagreement the fix
                    # closes. The ordinary companion rides along for the
                    # same reason every other admission here does.
                    "extern_complex_native_struct_arg.velo",
                    "extern_complex_native_struct_arg_ordinary.velo",
                    # scheduler-scale Slice B: the struct-RESULT twin. A
                    # wrong result-buffer size or a wrong field unpack is a
                    # native-vs-VM DIVERGE here, never caught by
                    # --emit-c --check (-fsyntax-only, never runs either
                    # side) or by the VM-only "_runs" row above.
                    "extern_complex_native_struct_result.velo",
                    # gitea #1869: a scalar result bound to a wider type
                    # (float, int | None) converts natively as on the VM;
                    # the park read the int bits as a double.
                    "extern_complex_bind_converts.velo"]
        if have_sqlite3:
            # R1: both sides fault at the Domain deadline (both print
            # only "before", rc 1 — a matching NONZERO rc is a real
            # parity verdict here, and the non-empty output keeps the
            # vacuous guard meaningful).
            rt_cases.append("extern_complex_deadline.velo")
        if _have_libpq():
            # T-CAP (b)'s review S1: no gate ever COMPILED pq's emitted
            # C, which is how four native-path Blockers shipped behind
            # green --emit-c regex rows. parity.sh compiles AND runs it
            # (the -isystem/-l come from --include-flags/--link-libs, wired in
            # T-INCLUDE), and the fixture is deterministic on a dead
            # handle — no server needed.
            rt_cases.append("pq_connect_fail.velo")
            # CPLX-LOOP-ROOT: the async surface's whole contract — the
            # drain loop included — through the standard tooling. This
            # is the leg the retired decline row promised.
            rt_cases.append("pq_async_fail.velo")
            # Row F14 (gitea #2022): connect_timeout ends a connect to a
            # silent listener, and statement_timeout rides in the startup
            # packet, on both backends.
            rt_cases.append("pq_timeouts.velo")
        if _have_glib_dev():
            # GIR5 + GIR1 together: THE GI NATIVE GATE OPENS. GIR1 made
            # the bare `-> None` complex call (g_main_loop_run) lower,
            # and GIR5 made the emitted C compilable without hand flags
            # — GLib needs TWO -isystem dirs and the alias row that earns
            # them. So the complete live round trip (mainloop on the
            # dedicated tier, timeouts firing the runtime stub, ticks
            # crossing the chan host into a velo channel, the pump
            # quitting the loop) is now compared against the VM by the
            # standard tooling instead of by hand: both print
            # 21/True/0/0.
            rt_cases.append("gi_emit_ticks.velo")
            # ...and the teardown-without-mainloop path (register, never
            # run a loop, exit): the docstring's compile-and-run claim
            # gets its pin (review Should-fix 3 — a test nobody has
            # watched run is a claim).
            rt_cases.append("emit_register.velo")
            # GI 7b: the GObject SIGNAL round trip — swapped connection,
            # emit_cast="GCallback" supplying the cast ISO C cannot
            # infer, the signal name crossing as a strdup'd handle so no
            # wrapper meets the GClosureNotify slot. Fires synchronously
            # on the velo thread; ^9$ alone pins connection + emission +
            # the swapped convention (three neuterings all fail it).
            rt_cases.append("gi_signal_cancel.velo")
            # GIR7: the view's u32/i32 widths off a real GError — the
            # 6a residue, whose only view fixture (lconv) declares str
            # and i8 members alone. Parity IS the layout check: the VM
            # walks a modelled offset layout, the C backend real member
            # access, so a wrong declared width diverges (measured —
            # `domain: u64` gives VM 1761753472/0/False against native
            # 42/4/True, parity exit 5).
            rt_cases.append("gi_error_view.velo")
            # T-CAP c (gitea #35): a counted C array — GI's textbook
            # `(const guint8 *data, gsize length)` shape — binds as
            # List[u8] via array_len=, the length auto-supplied and
            # never in the velo signature. The native wrapper builds a
            # fresh arena-allocated uint8_t[] and passes its own tracked
            # length (not the list's raw velo__len) so the codegen
            # OOM-fallback buffer and the reported length can never
            # drift apart — parity compiles+runs it and diffs against
            # the VM.
            rt_cases.append("gi_checksum_array.velo")
        if _have_gtk4_dev():
            # GTK4-NATIVE: THE SLICE'S WHOLE POINT. The GI epic's demo
            # existed only as a VM fixture because this box carries GTK
            # 3 runtime-only — nothing ever COMPILED the emitted C, and
            # an --emit-c row cannot see that class by construction
            # (--emit-c exits 0 on C that does not compile). GTK 4 has
            # headers here, so the demo's C is compiled and RUN against
            # the real toolkit and diffed against the VM: a window
            # really does flash, and both sides print 7/True/True/0.
            # The `gtk-4` alias earns the -lgtk-4 and the NINE -isystem
            # dirs that make that compile possible unaided.
            rt_cases.append("gtk4_hello.velo")
        # gitea #569 S0: the `runtime="complex"` half of the @extern
        # marshalling corpus, bound to the fixture library by bare soname
        # (tests/fixtures/extern_abi/, built beside this binary's build
        # tree). parity.sh finds it through VELO_PARITY_LIB_PATH, set for
        # THIS row only; the expected text is ABSOLUTE (parity alone would
        # pass a marshalling mistake both sides share). Absent library (a
        # build that did not configure tests/) = the row is not added.
        rt_lib_path = {}
        rt_expect = {}
        probe_dir = (Path(binary_path).resolve().parent.parent / "tests" /
                     "fixtures" / "extern_abi")
        if (probe_dir / "libvelo_extern_probe.so").is_file():
            rt_cases.append("extern_abi_complex.velo")
            rt_lib_path["extern_abi_complex.velo"] = str(probe_dir)
            rt_expect["extern_abi_complex.velo"] = (
                "both '30102\n255\n6 7\n12 [1, 2]\n178 [1, 2, 3]\n0'")
        else:
            print(f"⏭ SKIP parity_extern_abi_complex (no fixture library at "
                  f"{probe_dir})")
            skipped += 1
        # gitea #907: a dlopened library whose functions carry the compiler's
        # names runs its own. No library on Windows, whose images bind their
        # own calls: nothing to clash with there.
        clash_dir = (Path(binary_path).resolve().parent.parent / "tests" /
                     "fixtures" / "extern_clash")
        clash_lib = clash_dir / "libvelo_extern_clash.so"
        if clash_lib.is_file():
            rt_cases.append("extern_name_clash.velo")
            rt_lib_path["extern_name_clash.velo"] = str(clash_dir)
            rt_expect["extern_name_clash.velo"] = "both '3041\nTrue\nNone'"
        elif not common.TARGET_WINDOWS:
            print(f"⏭ SKIP parity_extern_name_clash (no fixture library at "
                  f"{clash_dir})")
            skipped += 2
        # gitea #927: a stream that fails loses bytes, and `run` says so. A
        # preloaded shim fails the pipe; the kernel has no such failure to ask
        # for. An ASan velo refuses a preload ahead of its runtime.
        fault_lib = (Path(binary_path).resolve().parent.parent / "tests" /
                     "fixtures" / "stream_fault" / "libvelo_stream_fault.so")
        rt_fault = {}
        if fault_lib.is_file():
            for fx, mode, want in (
                    ("subprocess_read_fault.velo", "read",
                     "both 'sh 1502\n0'"),
                    ("subprocess_write_fault.velo", "write",
                     "both 'cat 1507\n1507\n0'")):
                rt_cases.append(fx)
                rt_fault[fx] = mode
                rt_expect[fx] = want
        elif not common.TARGET_WINDOWS:
            print(f"⏭ SKIP parity_subprocess_*_fault (no {fault_lib})")
            skipped += 2
        print(f"\n🔧 Runtime-extern parity ({len(rt_cases)} fixtures, "
              f"dedicated tier).\n")
        env = msvc.export_env(menv or os.environ)
        env["VELO_EXTERN_SCHEDULERS"] = "1"
        env["VELO_BIN"] = binary_path
        for fx in rt_cases:
            name = f"parity_{Path(fx).stem}"
            if common.TARGET_WINDOWS and fx in NEEDS_POSIX_LIBC:
                print(f"⏭ SKIP {name} ({NEEDS_POSIX_LIBC_REASON})")
                skipped += 1
                continue
            print(f"🏃 [{name}] ", end="")
            try:
                cenv = env
                if fx in rt_lib_path:
                    cenv = dict(env)
                    cenv["VELO_PARITY_LIB_PATH"] = rt_lib_path[fx]
                if fx in rt_fault:
                    cenv = dict(env)
                    cenv["LD_PRELOAD"] = str(fault_lib)
                    cenv["VELO_STREAM_FAULT"] = rt_fault[fx]
                pr = run_capped(_parity_tool() + [str(SCRIPT_DIR / fx)],
                                    **TEXT_UTF8,
                                    timeout=t(180), env=cenv)
            except subprocess.TimeoutExpired:
                print(f"❌ FAIL (parity.sh {timeout_note(180)})")
                failed += 1
                continue
            out = pr.stdout + pr.stderr
            if fx in rt_fault and "ASan runtime does not come first" in out:
                print("⏭ SKIP (ASan velo)")
                skipped += 1
            elif pr.returncode != 0 or "PARITY ok" not in out:
                print(f"❌ FAIL (rc={pr.returncode})")
                print(out.strip()[:400])
                failed += 1
            elif "both ''" in out:
                print("❌ FAIL (vacuous: both sides empty — the tier env "
                      "did not reach a side)")
                failed += 1
            elif fx in rt_expect and rt_expect[fx] not in out:
                print("❌ FAIL (agreed on the wrong answer: expected "
                      f"{rt_expect[fx]!r})")
                print(out.strip()[:400])
                failed += 1
            else:
                print("✅ PASS")
                passed += 1
        # Preloaded, the library is in scope for the whole compile as well as
        # the run. An ASan velo refuses a preload ahead of its runtime, so
        # that build skips.
        if clash_lib.is_file():
            print("🏃 [extern_name_clash_preload] ", end="")
            cenv = dict(env)
            cenv["LD_PRELOAD"] = str(clash_lib)
            cenv["LD_LIBRARY_PATH"] = str(clash_dir)
            if sys.platform == "darwin":
                # dyld's names for the same two.
                cenv["DYLD_INSERT_LIBRARIES"] = str(clash_lib)
                cenv["DYLD_LIBRARY_PATH"] = str(clash_dir)
            try:
                pr = run_capped([binary_path, "--quiet",
                                 str(SCRIPT_DIR / "extern_name_clash.velo")],
                                **TEXT_UTF8, timeout=t(60), env=cenv)
            except subprocess.TimeoutExpired:
                print(f"❌ FAIL ({timeout_note(60)})")
                failed += 1
            else:
                if "ASan runtime does not come first" in pr.stderr:
                    print("⏭ SKIP (ASan velo)")
                    skipped += 1
                elif pr.returncode != 0 or pr.stdout != "3041\nTrue\n":
                    print(f"❌ FAIL (rc={pr.returncode})")
                    print((pr.stdout + pr.stderr).strip()[:400])
                    failed += 1
                else:
                    print("✅ PASS")
                    passed += 1
    else:
        skipped += len(["extern_complex_dispatch", "extern_complex_handle",
                        "extern_complex_uncalled",
                        "extern_noreturn_mainloop"])

    print(f"\n📊 Codegen-parity Summary: {passed} passed, {failed} failed, "
          f"{skipped} skipped (not parity targets: a NO_NATIVE_PARITY "
          f"fixture, a temp-cwd row on Windows, an FFI/sqlite3/CUDA-less "
          f"build, or compared by entry_err_cases).")
    return 0 if failed == 0 else 1
