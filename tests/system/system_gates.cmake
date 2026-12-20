# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# System rows: the source-tree gates (cases, spdx, census, hygiene, sizes) and
# their tooling.
# Included from the if(UNIX) block of tests/system/CMakeLists.txt (UNIX-only
# rows); shares its variables and directory scope.

# EVERY @case IN tests/lang_cases/ MUST BE NAMED BY A TEST. A case block is
# inert data; it runs only when some test passes its name to a helper, and
# nothing connects the two. An unregistered case looks exactly like coverage
# — comment, program, and all — while asserting nothing. Seven were found
# dead the first time this ran, one of them documenting a rejection that had
# since stopped happening. Needs no compiler or Python: sed, grep, comm.
add_test(
    NAME cases_registered
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_cases_registered.sh
            ${CMAKE_SOURCE_DIR}
)
set_tests_properties(cases_registered PROPERTIES TIMEOUT 600)

# ONE STDLIB LISTER: a stdlib package's modules sit in subdirectories, so
# a flat `stdlib/*.velo` glob (or a non-recursive CMake GLOB) misses them;
# every script lists the stdlib through tools/stdlib_files.sh.
add_test(
    NAME stdlib_lister_only
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_stdlib_lister.sh
            ${CMAKE_SOURCE_DIR}
)
set_tests_properties(stdlib_lister_only PROPERTIES TIMEOUT 120)
add_test(
    NAME stdlib_lister_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_stdlib_lister_selftest.sh
)
set_tests_properties(stdlib_lister_tooling PROPERTIES TIMEOUT 120)

# SPDX HEADERS: every tracked source file of a directory tools/check_spdx.areas
# names carries EXACTLY ONE SPDX line, within its first 5 lines, stating the
# license the table gives it (a C file: inside its first comment block), and
# the runtime/tool boundary holds: target sources, runtime includes, and the
# headers generated C can name. Exceptions are named, with a reason, in
# tools/check_spdx.allow; a stale entry fails. Needs no compiler.
add_test(
    NAME spdx_headers
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_spdx.sh ${CMAKE_SOURCE_DIR}
)
set_tests_properties(spdx_headers PROPERTIES TIMEOUT 600)

# ...and its self-test: a missing line, a duplicate, a wrong license per
# area, a late line, a C line outside the first comment, every allow-list
# shape, every boundary rule and the git (tracked-only) file set, each
# planted into a throwaway mktemp fixture and watched to fail (or, for a
# listed or untracked file, pass). Never touches the real tree.
add_test(
    NAME spdx_headers_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_spdx_selftest.sh
)
set_tests_properties(spdx_headers_tooling PROPERTIES TIMEOUT 600)

# tools/install_ubuntu_deps.sh (the new-box package list, docs/dev/new-box.md):
# group table, one dry-run apt-get line, --minimal/--without-wine subsets, the
# refusal without apt-get and an unknown option. Runs no apt, creates nothing;
# passes on a box without apt-get.
add_test(
    NAME install_ubuntu_deps_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/install_ubuntu_deps_selftest.sh
)
set_tests_properties(install_ubuntu_deps_tooling PROPERTIES TIMEOUT 120)

# Generated C carries its source's SPDX line and no license of velo's.
add_test(
    NAME emit_source_license
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_emit_license.sh
            $<TARGET_FILE:velo>
)
set_tests_properties(emit_source_license PROPERTIES TIMEOUT 600)

# tools/win_unit_tests.sh runs only the executables the current configure
# registered (gitea #884): a planted orphan .exe is warned about and not
# run; an unreadable or empty list fails. No wine needed.
add_test(
    NAME win_unit_tests_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/win_unit_tests_selftest.sh
)
set_tests_properties(win_unit_tests_tooling PROPERTIES TIMEOUT 120
                     SKIP_RETURN_CODE 77)

# A VM run makes the scheduler's wakeup pipe in ONE syscall (gitea #937):
# under strace, no flagless pipe and no F_GETFL/F_SETFL. Counts syscalls,
# never time; skips (77) without strace or ptrace.
add_test(
    NAME vm_run_syscalls
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_vm_run_syscalls.sh
            $<TARGET_FILE:velo>
)
set_tests_properties(vm_run_syscalls PROPERTIES TIMEOUT 300
                     SKIP_RETURN_CODE 77)

# EVERY FIXED FAULT WORDING HAS ONE COPY, READ BY BOTH BACKENDS (gitea #544
# S2). Fails when a faultmsg.h row is read by one backend only, or its
# wording is spelled again as a literal, or a native latch carries no
# message and is not on its TEXTLESS_OK allow-list (gitea #575); lists
# the VM-only wordings (docs/fault-convergence-design.md §4.1).
add_test(
    NAME faultmsg_census
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/faultmsg_census.sh
            ${CMAKE_SOURCE_DIR}
)
set_tests_properties(faultmsg_census PROPERTIES TIMEOUT 600
                     SKIP_RETURN_CODE 77)

# ...and its self-test (gitea #575): rule 4 (a TEXTLESS native latch not
# on the TEXTLESS_OK allow-list) is a claim until a planted latch fails
# it -- both a brand-new one and one over an allow-listed function's
# count, in a throwaway copy on the scratch root.
add_test(
    NAME faultmsg_census_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/faultmsg_census_selftest.sh
)
set_tests_properties(faultmsg_census_tooling PROPERTIES TIMEOUT 600
                     SKIP_RETURN_CODE 77)

# THE CORPUS VERDICT CENSUS TOOL (gitea #743 S0, DEC-743-5: a slice tool,
# not a gate -- only its self-test is a ctest row). Proves on a fixture
# tree that the census rows are sorted/deterministic, that a runaway
# (clock, memory, output) is a NAMED row under the cage with exit 3, and
# that --diff fails on a changed verdict. SKIP 77 without a systemd scope.
add_test(
    NAME checker_verdict_census_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/checker_verdict_census_selftest.sh
            $<TARGET_FILE:velo>
)
set_tests_properties(checker_verdict_census_tooling PROPERTIES
                     TIMEOUT 600 SKIP_RETURN_CODE 77)

# THE MSVC HOST EXPORT LIST IS COMPLETE (gitea #129/#304). An MSVC velo.exe
# exports only the .def cmake/host_exports.cmake derives from the stdlib's
# host @extern declarations; a symbol it misses fails only there, at run
# time ("not found in the host process"). This re-derives the set by an
# independent scan, diffs the two, and checks its own teeth on planted
# lists and throwaway stdlib shapes. Needs cmake, awk and comm only.
# A MESSAGE'S LINE END: a stdio text write to stderr or stdout, or any in
# a file whose writes are messages, goes through velo/text_out.h, which
# writes CRLF in a Windows process velo owns. Checks itself on a planted
# tree each run.
add_test(
    NAME text_eol
    COMMAND python3 ${CMAKE_SOURCE_DIR}/tools/check_text_eol.py
            ${CMAKE_SOURCE_DIR}
)
set_tests_properties(text_eol PROPERTIES TIMEOUT 300)

add_test(
    NAME host_exports_complete
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_host_exports.sh
            ${CMAKE_SOURCE_DIR}
)
set_tests_properties(host_exports_complete PROPERTIES TIMEOUT 600)

# WHAT THE EXECUTABLE EXPORTS (gitea #907). A dlopened library binds to the
# executable first, so every exported name is one it cannot have for itself:
# an unprefixed name or a tool target's name needs a reasoned row. Checks
# its own teeth on planted names. Needs nm (skips 77 without).
add_test(
    NAME dynamic_exports
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_dynamic_exports.sh
            $<TARGET_FILE:velo> $<TARGET_FILE_DIR:velo_lang>
            ${CMAKE_SOURCE_DIR}/tools/dynamic_exports_allow.txt
)
set_tests_properties(dynamic_exports PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 300)

# THE VENDORED ZLIB IS PREFIXED (docs/zlib-design.md section 2): every name
# it defines in libvelo_lib.a is velo_z_*, so an app that also links a
# system libz never has two of one. Checks its own teeth on a planted name.
# Needs nm (skips 77 without).
add_test(
    NAME zlib_symbols
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_zlib_symbols.sh
            $<TARGET_FILE:velo_lib>
)
set_tests_properties(zlib_symbols PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 300)

# NO STB_IMAGE SYMBOL LEAVES THE RUNTIME (docs/image-design.md section 5):
# imagepng.c compiles stb_image.h static, so its member exports only
# velo_png_*. Checks its own teeth on a planted name. Needs nm (skips 77
# without).
add_test(
    NAME stb_symbols
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_stb_symbols.sh
            $<TARGET_FILE:velo_lib>
)
set_tests_properties(stb_symbols PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 300)

# THE VENDORED LIBSODIUM IS PREFIXED (docs/sodium-design.md section 2):
# every name its members define in libvelo_lib.a is velo_sodium_*, so an app
# that also links its own libsodium never has two of one. Checks its own
# teeth on a planted name. Needs nm (skips 77 without).
add_test(
    NAME sodium_symbols
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/sodium_symbols.sh check
            $<TARGET_FILE:velo_lib>
)
set_tests_properties(sodium_symbols PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 300)

# UPSTREAM'S TESTS AGAINST VELO'S LIBSODIUM (docs/sodium-design.md section
# 9): the pinned release fetched, the vendored files held to its bytes, and
# 60 of upstream's test programs built with velo_sodium_config.h against the
# archive the build made; the MinGW twin runs them under wine (skips 77
# without build-win or wine64). Offline: skips 77. MSVC registers the same
# gate through the .cmake script (tests/system/CMakeLists.txt).
add_test(
    NAME sodium_upstream
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/sodium_upstream.sh ${CMAKE_BINARY_DIR}
)
# TIMEOUT above the script's own 1800 s cage clock, so it reports its outcome.
set_tests_properties(sodium_upstream PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 2100)
add_test(
    NAME sodium_upstream_win
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/sodium_upstream.sh --win
            ${CMAKE_SOURCE_DIR}/build-win
)
set_tests_properties(sodium_upstream_win PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 2100)

# PNG BOTH WAYS AGAINST PILLOW (docs/image-design.md IM2): velo decodes the
# PNGs Pillow writes and Pillow reads the ones velo encodes, pixels and text
# checked against numpy on each side. Skips 77 without python3, Pillow,
# NumPy or a memory cage.
add_test(
    NAME image_png_pillow
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/png_pillow_check.sh
            $<TARGET_FILE:velo> ${CMAKE_SOURCE_DIR}
)
set_tests_properties(image_png_pillow PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 600)

# RESIZE AGAINST PILLOW (docs/image-design.md section 4, IM3): velo's
# `Image.resize` of Pillow-written sources against Pillow's own resize,
# BILINEAR equal in Pillow's pass order. Skips 77 without python3, Pillow,
# NumPy or a memory cage.
add_test(
    NAME image_resize_pillow
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/image_resize_pillow_check.sh
            $<TARGET_FILE:velo> ${CMAKE_SOURCE_DIR}
)
set_tests_properties(image_resize_pillow PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 600)

# HOSTILE PNGS THROUGH BOTH BACKENDS (docs/image-design.md section 7, IM4):
# tools/image_fuzz_smoke.sh runs tests/system/scripts/image_fuzz.velo's
# seeded hostile PNGs (truncations, bit flips, IHDR extremes, the IDAT
# bomb, text floods) through tools/parity.sh, and through parity-asan /
# parity-ubsan when those builds are fresh; it fails on a disagreement, a
# crash, a hang, a cap kill or a generator below its floor. Skips 77
# without a memory cage.
add_test(
    NAME image_fuzz_smoke
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/image_fuzz_smoke.sh
            ${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}
)
set_tests_properties(image_fuzz_smoke PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 900)

# THE DECLINE CENSUS (gitea #326): "track how many programs decline over
# time, and pick the next lowering targets from data instead of from
# review findings." A REPORT rung, on the bench_lang_eval_runs pattern —
# it FAILS only if the tool itself breaks (a malformed manifest, a
# missing report fragment, an emitter runaway), never on the counts
# themselves; see tools/decline_census.sh's own header for the full
# argument and the exact cost measurement behind the default-OFF
# tests/lang_cases/ sweep (~7-8 minutes there alone, vs ~24s for the four
# corpora this rung sweeps by default). VELO_DECLINE_CENSUS_LANG_CASES=1
# opts a by-hand run into the full sweep this issue's own report was
# generated with (docs/reports/declines-<date>.md, gitea #326); the
# checked-in docs/reports/declines-baseline.json is what the NEXT such
# run's own delta section compares against.
add_test(
    NAME decline_census
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/decline_census.sh
            $<TARGET_FILE:velo> ${CMAKE_SOURCE_DIR}
)
set_tests_properties(decline_census PROPERTIES TIMEOUT 600)

# THE REWIND CENSUS AND ITS RATCHET (gitea #1158): `--why-not-rewind` over
# every velo source file in the tree against tools/rewind_baseline.txt. It
# fails when a loop that rewound before refuses now, or when a rule's
# refused count grows; a widened rule lowers the baseline in its own
# commit. NIGHTLY (tools/nightly_set.txt): ~10 s, woken in a lane by the
# `nightly-rewind` row of tools/ladder_paths.tsv.
add_test(
    NAME rewind_census
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/rewind_census.sh
            $<TARGET_FILE:velo> ${CMAKE_SOURCE_DIR}
)
set_tests_properties(rewind_census PROPERTIES TIMEOUT 900)

# ...and its teeth over a stub velo: a lost loop, a grown rule, a runaway.
add_test(
    NAME rewind_census_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/rewind_census_selftest.sh
)
set_tests_properties(rewind_census_tooling PROPERTIES
                     TIMEOUT 600 SKIP_RETURN_CODE 77)

# THE XML CONFORMANCE CENSUS (gitea #297 X5, docs/xml-design.md section 7):
# fetches the W3C suite into the scratch area (checksum-pinned, never in the
# tree), runs every case through xml.parse on the VM and natively, and fails
# on any change from tools/xml_conformance.tsv. Offline it SKIPS (77).
# NIGHTLY (tools/nightly_set.txt), woken in a lane by the xml module or the
# census itself (`nightly-xmlconf` row of tools/ladder_paths.tsv).
add_test(
    NAME xml_conformance
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/xml_conformance.sh
            ${CMAKE_BINARY_DIR}
)
set_tests_properties(xml_conformance PROPERTIES
                     ENVIRONMENT "VELO_BIN=$<TARGET_FILE:velo>"
                     TIMEOUT 900 SKIP_RETURN_CODE 77)

# ...and its teeth with no network: a file:// archive and a stub velo.
add_test(
    NAME xml_conformance_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/xml_conformance_selftest.sh
)
set_tests_properties(xml_conformance_tooling PROPERTIES
                     TIMEOUT 300 SKIP_RETURN_CODE 77)

# THE TOML CONFORMANCE CENSUS (gitea #1597 T3, docs/settings-design.md
# section 8): fetches toml-test into the scratch area (checksum-pinned, never
# in the tree), runs every document of its TOML 1.0 and 1.1 lists through
# toml.parse on the VM and natively, each valid one compared with the suite's
# JSON, and fails on any change from tools/toml_conformance.tsv. Offline it
# SKIPS (77). NIGHTLY (tools/nightly_set.txt), woken in a lane by the toml
# module or the census itself (`nightly-tomlconf`).
add_test(
    NAME toml_conformance
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/toml_conformance.sh
            ${CMAKE_BINARY_DIR}
)
set_tests_properties(toml_conformance PROPERTIES
                     ENVIRONMENT "VELO_BIN=$<TARGET_FILE:velo>"
                     TIMEOUT 900 SKIP_RETURN_CODE 77)

# ...and its teeth with no network: a file:// archive and a stub velo.
add_test(
    NAME toml_conformance_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/toml_conformance_selftest.sh
)
set_tests_properties(toml_conformance_tooling PROPERTIES
                     TIMEOUT 300 SKIP_RETURN_CODE 77)

# THE CSV ORACLE (gitea #1348 C1b, docs/csv-design.md section 10): Python's
# csv module judges seeded files per dialect read, and row sets written, by
# the csv module on the VM and natively; a case agrees or is a known
# departure of tools/csv_oracle_known.tsv. Without python3 it SKIPS (77).
# NIGHTLY (tools/nightly_set.txt), woken in a lane by the csv module or the
# oracle (`nightly-csvoracle`).
add_test(
    NAME csv_oracle
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/csv_oracle.sh ${CMAKE_BINARY_DIR}
)
set_tests_properties(csv_oracle PROPERTIES
                     ENVIRONMENT "VELO_BIN=$<TARGET_FILE:velo>"
                     TIMEOUT 1800 SKIP_RETURN_CODE 77)

# THE PYNACL ORACLE (gitea #2171 S3, docs/sodium-design.md section 9):
# PyNaCl opens and verifies what the `sodium` module seals and signs on the
# VM and natively, and velo opens and verifies what PyNaCl made. Without
# python3 or PyNaCl it SKIPS (77). NIGHTLY (tools/nightly_set.txt), woken by
# the module, its rows or the oracle (`nightly-sodium-oracle`).
add_test(
    NAME sodium_pynacl
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/sodium_pynacl.sh ${CMAKE_BINARY_DIR}
)
set_tests_properties(sodium_pynacl PROPERTIES
                     ENVIRONMENT "VELO_BIN=$<TARGET_FILE:velo>"
                     TIMEOUT 900 SKIP_RETURN_CODE 77)

# THE CSV-SPECTRUM CENSUS (DEC-CSV-1): fetches csv-spectrum into the scratch
# area (checksum-pinned, never in the tree), reads every file with
# csv.dict_rows on the VM and natively, compared with the suite's JSON, and
# fails on any change from tools/csv_spectrum.tsv. Offline it SKIPS (77).
# NIGHTLY, woken like the oracle (`nightly-csvoracle`).
add_test(
    NAME csv_spectrum
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/csv_spectrum.sh ${CMAKE_BINARY_DIR}
)
set_tests_properties(csv_spectrum PROPERTIES
                     ENVIRONMENT "VELO_BIN=$<TARGET_FILE:velo>"
                     TIMEOUT 900 SKIP_RETURN_CODE 77)

# THE CSV ENGINES (gitea #1348 C5c, docs/csv-design.md 7.2): both backends
# call the one C scanner, so parity cannot see its bugs; seeded inputs read
# through it and through the velo reference engine (a copy of csv.velo with
# `_REFERENCE` set), whole and in every piece size up to 9, must answer the
# same rows and errors, on the VM and natively. NIGHTLY, woken by the csv
# module, the scanner and the gate's own files (`nightly-csvengines`).
add_test(
    NAME csv_engines
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/csv_engines.sh ${CMAKE_BINARY_DIR}
)
set_tests_properties(csv_engines PROPERTIES
                     ENVIRONMENT "VELO_BIN=$<TARGET_FILE:velo>"
                     TIMEOUT 1800)

# ...and the teeth of both with no network: a stub velo and a file:// archive.
add_test(
    NAME csv_oracle_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/csv_oracle_selftest.sh
)
set_tests_properties(csv_oracle_tooling PROPERTIES
                     TIMEOUT 300 SKIP_RETURN_CODE 77)

# THE PTRIE K-BUCKET STUDY BUILD (gitea #1102): -DVELO_PTRIE_KB=8 is off
# by default, so no other rung compiles it. These build a dir of their own
# (inside the build dir) and run test_ptrie*/test_qsbr* there, plain and
# under ASan. NIGHTLY (tools/nightly_set.txt): about a minute each,
# and no diff wakes them in a lane.
add_test(NAME ptrie_kb8
         COMMAND sh ${CMAKE_SOURCE_DIR}/tools/ptrie_kb_gate.sh plain 8
                 ${CMAKE_BINARY_DIR})
set_tests_properties(ptrie_kb8 PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 3600
                     PROCESSORS 4)
add_test(NAME ptrie_kb8_asan
         COMMAND sh ${CMAKE_SOURCE_DIR}/tools/ptrie_kb_gate.sh asan 8
                 ${CMAKE_BINARY_DIR})
set_tests_properties(ptrie_kb8_asan PROPERTIES SKIP_RETURN_CODE 77
                     TIMEOUT 3600 PROCESSORS 4)

# THE RESOLVED-AST CONTRACT, SWEPT (gitea #323): docs/lang/resolved-
# ast.md's field x kind x writer x readers table is enforced in-process
# for free by every ctest case that reaches native emission on this
# Debug build (codegen_emit's NDEBUG-gated abort) -- this is the
# DEDICATED, clearly-named rung on top of that, so a violation fails
# under THIS gate's own name rather than as a bare "Subprocess aborted"
# inside whichever other gate's sweep happens to touch the program
# first. tools/ast_verify_corpus.sh's own header has the full argument
# for its corpus choice (examples/, apps-velo/, modules/, bench/ when
# built; tests/lang_cases/ is deliberately left to test_lang_codegen's
# own in-process, always-on coverage of the identical guard).
add_test(
    NAME ast_verify_resolved_corpus
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/ast_verify_corpus.sh
            $<TARGET_FILE:velo> ${CMAKE_SOURCE_DIR}
)
set_tests_properties(ast_verify_resolved_corpus PROPERTIES
                     TIMEOUT 600 SKIP_RETURN_CODE 77)

# THE REFLECT/REIFY ROUND-TRIP + OPAQUE-COVERAGE CENSUS (gitea #323 S2):
# every TASK_DECL in the corpus (top-level and every struct/enum method)
# round-tripped through the curated `ast` stdlib module's marshaller
# (astvalue.c) and compared structurally against the original -- a
# MISMATCH is a reflect/reify BUG, never silently absorbed. The SAME
# sweep tallies every node that still falls back to `Opaque` by its
# ORIGINAL AST kind and compares the aggregate against the checked-in
# docs/reports/ast-opaque-baseline.txt, so curated coverage can only
# GROW: a regression (more Opaque than the baseline allows) fails this
# gate, an improvement only asks for a re-baseline. tools/ast_census.sh's
# own header has the full corpus choice and the teeth this gate was
# built against.
add_test(
    NAME ast_roundtrip_census
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/ast_census.sh
            $<TARGET_FILE:velo> ${CMAKE_SOURCE_DIR}
)
set_tests_properties(ast_roundtrip_census PROPERTIES
                     TIMEOUT 600 SKIP_RETURN_CODE 77)

# THE PRINT LEG'S OWN FAST SMOKE TEST (gitea #323 S2): "parse -> reflect
# -> print -> parse -> compare" over a small, curated set, as a sub-
# second standalone check of the mechanism -- the REAL coverage is
# `ast_roundtrip_census` above, which enables `--ast-print-roundtrip`
# over the whole corpus (clean: 1455 ok, 0 mismatch, 0 error, 575
# skipped for a documented reason). `--ast-print-roundtrip` stays
# opt-in on the CLI only because it compiles a second, throwaway copy
# of the `ast` module, a cost an ordinary --ast-roundtrip run should
# not always pay -- see tools/ast_print_roundtrip_smoke.sh's own header
# for the bugs scaling this to the full corpus found during development
# (all fixed).
add_test(
    NAME ast_print_roundtrip_smoke
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/ast_print_roundtrip_smoke.sh
            $<TARGET_FILE:velo> ${CMAKE_SOURCE_DIR}
)
set_tests_properties(ast_print_roundtrip_smoke PROPERTIES TIMEOUT 300)

# --ast-census-impl ROUTING (gitea #375): the flag/env really selects
# which census implementation check_program runs (the two agree on every
# answer, so only the report's routing witnesses can tell).
add_test(
    NAME ast_census_impl_routing
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/ast_census_impl_smoke.sh
            $<TARGET_FILE:velo> ${CMAKE_SOURCE_DIR}
)
set_tests_properties(ast_census_impl_routing PROPERTIES TIMEOUT 120)

# THE DIFFERENTIAL FUZZER'S SMOKE TEST (gitea #322): tools/fuzz/gen.velo
# (a generator+printer written IN velo, over the curated `ast` stdlib
# module) builds random well-typed programs; tools/fuzz.sh runs each
# through tools/parity.sh (VM vs native). This rung runs a FIXED small
# seed range (tools/fuzz_smoke.sh's own header: seeds 35..49, ~20s on
# a busy box; since gitea #372 slice 3 a third of them run the
# concurrency family at 2 cores, hence PROCESSORS 2) and fails on
# either a GENERATOR bug (a generated program the checker rejects --
# every one is designed to type-check) or an UNLISTED finding (a parity.sh class-4/5/6 result whose signature is
# not in tests/fuzz_known_findings.txt) -- a listed one is expected
# noise and does not fail the rung, on the decline_census/
# bench_lang_eval_runs pattern of "a report becomes a gate over a fixed
# small input, without turning its own counts into a threshold". Since
# gitea #372 it also fails when the generator's AST-KIND COVERAGE (how
# many curated `ast` variants the range produced, `fuzz.sh --coverage`)
# drops below tests/fuzz_coverage_floor.txt -- a ratchet on the
# generator, never on a backend number. See tools/fuzz_smoke.sh and
# docs/fuzzer.md for the full design.
add_test(
    NAME fuzz_smoke
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/fuzz_smoke.sh
            $<TARGET_FILE:velo> ${CMAKE_SOURCE_DIR}
)
set_tests_properties(fuzz_smoke PROPERTIES TIMEOUT 300 PROCESSORS 2
                     ENVIRONMENT "VELO_BUILD_DIR=${CMAKE_BINARY_DIR}")

# EVERY FIXED LOOPBACK TCP PORT LITERAL MUST BE UNIQUE (gitea #137). Two
# DIFFERENT loopback test cases sharing a compile-time port literal
# collide when they run concurrently (`ctest -j16`, two codegen suites
# racing in two clones) — the census for #137 found this LIVE (two pairs
# in tests/lang_cases/codegen.velo shared a port before this gate
# existed). Needs no compiler: sed/grep/awk over the .velo corpus.
add_test(
    NAME loopback_ports_unique
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_loopback_ports.sh
            ${CMAKE_SOURCE_DIR}
)
set_tests_properties(loopback_ports_unique PROPERTIES TIMEOUT 120)

# ...and its self-test: a throwaway corpus, one scenario per row, the
# narrowing (a result-valued literal is no port) and the fixed-port and
# duplicate refusals pinned.
add_test(
    NAME loopback_ports_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_loopback_ports_selftest.sh
)
set_tests_properties(loopback_ports_tooling PROPERTIES TIMEOUT 120)

# THE CHECKER FRAME-BUDGET GATE (gitea #191): compiles typecheck.c and
# its gitea #401 split siblings (and reports, without gating, codegen.c)
# with -fstack-usage straight from
# its own compile_commands.json entry, and fails if any frame not on
# the tool's own documented exception list is at or above 2 KiB -- a
# proxy for the MSVC stack overflow this slice exists to fix (MSVC
# gives every local its own slot where GCC overlaps sibling scopes, so
# a GCC-measured frame a few KB is "several times larger" there).
# Skips visibly (77) on a non-Debug CMAKE_BUILD_TYPE (the known-over list
# is tuned to unoptimised frames) or without compile_commands.json (needs
# CMAKE_EXPORT_COMPILE_COMMANDS, ON by default) or a compiler that
# rejects -fstack-usage (MSVC itself, some clang builds) -- this
# ladder runs GCC, so that is the common case; see the script's own
# header.
add_test(
    NAME checker_frame_budget
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_frame_budget.sh
            ${CMAKE_BINARY_DIR}
)
set_tests_properties(checker_frame_budget PROPERTIES
                     SKIP_RETURN_CODE 77 TIMEOUT 120)

# EVERY R<n> RULE IN docs/lang/naming.md MUST HAVE A UNIQUE NUMBER (gitea
# #150). The census is a hand-maintained, append-only numbered list across
# many independently-landed slices; three numbers (R35, R38, R39) were each
# claimed twice by slices that landed in parallel, and a cross-reference
# elsewhere in the docs had already cited the same number meaning two
# different rules. Needs no compiler or Python: grep, sort, uniq.
add_test(
    NAME naming_rules_unique
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_naming_rules.sh
            ${CMAKE_SOURCE_DIR}
)
set_tests_properties(naming_rules_unique PROPERTIES TIMEOUT 60)

# ...and its self-test: the numbering across every naming file, a garbled
# row head, a conflict marker, a repeated NEWS bullet, and the real
# `merge=union` path through git (gitea #1998). Needs sh, grep, git.
add_test(
    NAME naming_rules_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_naming_rules_selftest.sh
)
set_tests_properties(naming_rules_tooling PROPERTIES TIMEOUT 120)

# THE CLASSIFIER-APP EXIT CRITERION, MADE MECHANICAL (gitea #187,
# DEC-CLS-7). docs/classifier-app-design.md's own exit criterion is exact
# — "the §1 listings compile unchanged", byte for byte — and that was a
# claim a reader had to verify by eye until now. This diffs each of the
# doc's §1.4/§1.5 fenced listings against its own example file, so a
# one-character edit to either side goes red. Needs no compiler: awk,
# diff, mktemp.
add_test(
    NAME classifier_examples_match_listings
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_listing_match.sh
            ${CMAKE_SOURCE_DIR}
)
set_tests_properties(classifier_examples_match_listings PROPERTIES
                     TIMEOUT 60)


# ...and a self-test for THAT gate's second shape: a DUPLICATE `@case`
# name. velo_case() refuses a duplicate outright, and the registration
# check could not see one either, since a duplicate is "named by a test" exactly as the original is
# and the name list is sorted-unique, which collapses them before anything
# is counted. A guard that cannot fail is the very class these
# gates exist to close, so this makes it fail on demand: neuter the
# duplicate check and cases 3-4 go red, neuter the registration check and
# case 2 does. Runs against throwaway corpora under mktemp, never the real
# tests/lang_cases.
add_test(
    NAME cases_gate_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/cases_gate_selftest.sh
)
set_tests_properties(cases_gate_tooling PROPERTIES TIMEOUT 600)

# CELL-TAG GATE (gitea #72: built by slice S0 for the uniform value's tag,
# NARROWED by S5, docs/vm-debox-design.md §R8). The bare value view
# velo_lang_value_t has no tag since S5 -- the compiler proves no reader of
# a uniform tag exists -- and the one tagged type is the cell
# (velo_lang_cell_t). Every read of a cell's tag goes through
# VELO_LANG_CELL_TAG_READ() (include/velo/lang/value.h); this gate fails
# on a BARE `.tag` read in the scanned VM/runtime sources and pins the
# count of sanctioned reads. Needs no compiler: grep, sed, mktemp.
add_test(
    NAME value_tag_reads
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_value_tag_reads.sh
            ${CMAKE_SOURCE_DIR}
)
set_tests_properties(value_tag_reads PROPERTIES TIMEOUT 600)

# ...and its self-test, on the cases_gate_tooling pattern: a new gate is a
# claim until its bug is replanted. Plants the exact defect (a stray bare
# `.tag` read of a cell) into a throwaway fixture and watches the gate go
# red, then pins the two heuristics that make its file-scoped,
# dot-form-only design safe (a WRITE is never flagged; an unrelated
# struct's `->tag` is never flagged either).
# Runs entirely against throwaway fixtures under mktemp, never the real
# src/velo/lang.
add_test(
    NAME value_tag_reads_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_value_tag_reads_selftest.sh
)
set_tests_properties(value_tag_reads_tooling PROPERTIES TIMEOUT 600)

# PTRIE NODE-ACCESS SEAM (docs/shared-collections-runtime.md §7.2 (f)):
# ptrie_node.inc poisons the node field names after its accessors, so a
# walker that reads a field does not compile. Compiles ptrie.c clean, then
# a copy with a planted field read, which must fail on the poison. Skips
# (77) on a compiler without `#pragma GCC poison`.
add_test(
    NAME ptrie_node_seam
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_ptrie_node_seam.sh
            ${CMAKE_SOURCE_DIR} ${CMAKE_C_COMPILER}
)
set_tests_properties(ptrie_node_seam PROPERTIES TIMEOUT 600
                     SKIP_RETURN_CODE 77)

# COMMENT-HYGIENE GATE (gitea #836, #848; CLAUDE.md "Comments are for a
# FUTURE reader"). Fails on an issue number or history phrase in a C
# comment line the diff against the merge-base adds under src/ and
# include/ (nothing added passes). Needs no compiler: awk, grep, git.
add_test(
    NAME comment_hygiene
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_comment_hygiene.sh
            ${CMAKE_SOURCE_DIR}
)
set_tests_properties(
    comment_hygiene PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77
)

# ...and its self-test: planted rows against throwaway fixtures (a new
# added ref reds it, a removed one passes, a .gen.c is ignored).
add_test(
    NAME comment_hygiene_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_comment_hygiene_selftest.sh
)
set_tests_properties(comment_hygiene_tooling PROPERTIES TIMEOUT 600)

# CONFLICT-MARKER GATE (gitea #1857): fails on an added git conflict marker
# line (`<<<<<<< `, `=======`, `>>>>>>> ` at column 0) in any text file of the
# diff against the merge-base. Needs only sh, awk, git; the pre-commit hook
# runs it on the staged diff and a docs-gates row wakes it in the docs tier.
add_test(
    NAME conflict_markers
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_conflict_markers.sh
            ${CMAKE_SOURCE_DIR}
)
set_tests_properties(
    conflict_markers PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77
)

# ...and its self-test: planted markers against throwaway repos.
add_test(
    NAME conflict_markers_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_conflict_markers_selftest.sh
)
set_tests_properties(conflict_markers_tooling PROPERTIES TIMEOUT 600)

# DOC LINKS RESOLVE (tools/check_doc_links.py): every relative markdown
# link and #anchor in docs/, CLAUDE.md, NEWS.md and README.md names an
# existing file and a real heading. Read-only, python3 only, well under a
# second. A docs-read row of tools/ladder_paths.tsv wakes it on a doc diff.
add_test(
    NAME doc_links
    COMMAND python3 -I ${CMAKE_SOURCE_DIR}/tools/check_doc_links.py
            ${CMAKE_SOURCE_DIR}
)
set_tests_properties(doc_links PROPERTIES TIMEOUT 120)

# ...and its self-test: a broken relative link, a broken anchor, a
# bold-text pseudo-anchor, a broken self anchor and a dead directory link
# each fail; valid links and links inside code are accepted.
add_test(
    NAME doc_links_tooling
    COMMAND python3 -I ${CMAKE_SOURCE_DIR}/tools/check_doc_links.py
            --selftest
)
set_tests_properties(doc_links_tooling PROPERTIES TIMEOUT 120)

# THE PUBLIC TREE (tools/public_tree.sh, tools/public_exclude.txt): the
# export's self-test over throwaway repos (a planted internal marker, a link
# to an excluded file, a bad outdir), and a real export of this tree that
# must configure with the excluded files absent and pass the doc, license
# and size gates. Neither runs in the exported tree itself.
if(EXISTS ${CMAKE_SOURCE_DIR}/tools/public_tree_selftest.sh)
    add_test(
        NAME public_tree_tooling
        COMMAND sh ${CMAKE_SOURCE_DIR}/tools/public_tree_selftest.sh
    )
    set_tests_properties(public_tree_tooling PROPERTIES TIMEOUT 300)
endif()
if(EXISTS ${CMAKE_SOURCE_DIR}/tools/public_tree_export_check.sh)
    add_test(
        NAME public_tree_export
        COMMAND sh ${CMAKE_SOURCE_DIR}/tools/public_tree_export_check.sh
                ${CMAKE_SOURCE_DIR}
    )
    set_tests_properties(public_tree_export PROPERTIES TIMEOUT 900
                         SKIP_RETURN_CODE 77)
endif()
# The check before a release export goes onto the public master
# (tools/public_push_check.sh): its self-test over a throwaway public repo.
if(EXISTS ${CMAKE_SOURCE_DIR}/tools/public_push_check_selftest.sh)
    add_test(
        NAME public_push_check_tooling
        COMMAND sh ${CMAKE_SOURCE_DIR}/tools/public_push_check_selftest.sh
    )
    set_tests_properties(public_push_check_tooling PROPERTIES TIMEOUT 300)
endif()

# What MSVC refuses and GCC/clang accept (tools/check_msvc_hygiene.py): an
# identifier a Windows header defines as a macro (`small`, `interface`, ...)
# and a static aggregate initialised from a `static const` variable. Whole
# tree, python3 only; it checks itself on a planted tree on every run.
add_test(
    NAME msvc_hygiene
    COMMAND python3 ${CMAKE_SOURCE_DIR}/tools/check_msvc_hygiene.py
            ${CMAKE_SOURCE_DIR}
)
set_tests_properties(msvc_hygiene PROPERTIES TIMEOUT 300)

# ...and its self-test alone (also run first by the gate): a planted
# `size_t small`, `int interface`, `int ERROR` and a static array over a
# const pointer each fail, a clean tree and an `msvc-ok` line pass.
add_test(
    NAME msvc_hygiene_tooling
    COMMAND python3 ${CMAKE_SOURCE_DIR}/tools/check_msvc_hygiene.py
            --selftest
)
set_tests_properties(msvc_hygiene_tooling PROPERTIES TIMEOUT 120)

# Every .velosh under tests/ is a script shellcheck accepts (gitea #10).
add_test(
    NAME velosh_shellcheck
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_velosh_shellcheck.sh
            ${CMAKE_SOURCE_DIR}
)
set_tests_properties(velosh_shellcheck PROPERTIES
                     TIMEOUT 600 SKIP_RETURN_CODE 77)

# ...and its self-test over a planted shellcheck.
add_test(
    NAME velosh_shellcheck_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_velosh_shellcheck_selftest.sh
)
set_tests_properties(velosh_shellcheck_tooling PROPERTIES TIMEOUT 600)

# FILE-SIZE RATCHET (gitea #856). A touched file over 3000 lines (.md:
# 1500) may not grow and a new one may not exceed it, unless it has a row
# in tools/file_size_allow.txt. Needs only sh, awk, git.
add_test(
    NAME file_size
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_file_size.sh
            ${CMAKE_SOURCE_DIR}
)
set_tests_properties(file_size PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77)

# A trivial native program's loadable bytes stay under the ceiling
# tools/bin_size_allow.txt records for this build type (gitea #526).
add_test(
    NAME bin_size
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_bin_size.sh
            $<TARGET_FILE:velo> ${CMAKE_SOURCE_DIR} "${CMAKE_BUILD_TYPE}"
            "${CMAKE_C_FLAGS}"
)
set_tests_properties(bin_size PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77)

# ...and its verdicts over a fake velo and a throwaway root.
add_test(
    NAME bin_size_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_bin_size_selftest.sh
            ${CMAKE_SOURCE_DIR}
)
set_tests_properties(bin_size_tooling PROPERTIES TIMEOUT 600
                     SKIP_RETURN_CODE 77)

# ...and its self-test over throwaway repos with tiny thresholds.
add_test(
    NAME file_size_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_file_size_selftest.sh
)
set_tests_properties(file_size_tooling PROPERTIES TIMEOUT 600)

# tools/arm_smoke.sh (the manual ARM run on the NAS) over a fake ssh, scp
# and shell-script "binaries": its guards and its pass/fail/skip table.
if(EXISTS ${CMAKE_SOURCE_DIR}/tools/arm_smoke_selftest.sh)
    add_test(
        NAME arm_smoke_tooling
        COMMAND sh ${CMAKE_SOURCE_DIR}/tools/arm_smoke_selftest.sh
    )
    set_tests_properties(arm_smoke_tooling PROPERTIES TIMEOUT 120
                         SKIP_RETURN_CODE 77)
endif()

# tools/finish_slice.sh (a lane's regenerate, review, ladder, commit,
# submit; docs/landq-design.md section 12) over a fake main and clone.
if(EXISTS ${CMAKE_SOURCE_DIR}/tools/finish_slice_selftest.sh)
    add_test(
        NAME finish_slice_tooling
        COMMAND sh ${CMAKE_SOURCE_DIR}/tools/finish_slice_selftest.sh
    )
    set_tests_properties(finish_slice_tooling PROPERTIES TIMEOUT 300)
endif()

# tools/remote_ladder.sh (a lane ladder on a remote box, its verdict bound
# to the tree on super; docs/dev/verify-ladder.md) over a fake box: a local
# directory reached through a stub ssh.
if(EXISTS ${CMAKE_SOURCE_DIR}/tools/remote_ladder_selftest.sh)
    add_test(
        NAME remote_ladder_tooling
        COMMAND sh ${CMAKE_SOURCE_DIR}/tools/remote_ladder_selftest.sh
    )
    set_tests_properties(remote_ladder_tooling PROPERTIES TIMEOUT 300
                         SKIP_RETURN_CODE 77)
endif()

# tools/lane_fetch.sh (pushed master into refs/remotes/gitea/master) and
# tools/landed.sh (has a branch landed on the base?) over throwaway repos.
if(EXISTS ${CMAKE_SOURCE_DIR}/tools/lane_fetch_selftest.sh)
    add_test(
        NAME lane_fetch_tooling
        COMMAND sh ${CMAKE_SOURCE_DIR}/tools/lane_fetch_selftest.sh
    )
    set_tests_properties(lane_fetch_tooling PROPERTIES TIMEOUT 600)
endif()
if(EXISTS ${CMAKE_SOURCE_DIR}/tools/landed_selftest.sh)
    add_test(
        NAME landed_tooling
        COMMAND sh ${CMAKE_SOURCE_DIR}/tools/landed_selftest.sh
    )
    set_tests_properties(landed_tooling PROPERTIES TIMEOUT 600)
endif()

# tools/orch_backup.sh and `loopboard backup`: a run against two local
# dirs standing in for the NAS and the Mac, both restores, the secret
# refusal, a lossy destination and retention. Needs the optional sqlite3.
if(VELO_HAVE_SQLITE3)
 if(EXISTS ${CMAKE_SOURCE_DIR}/tools/orch_backup_selftest.sh)
        add_test(
            NAME orch_backup_tooling
            COMMAND sh ${CMAKE_SOURCE_DIR}/tools/orch_backup_selftest.sh
                    $<TARGET_FILE:velo>
        )
        set_tests_properties(orch_backup_tooling PROPERTIES
            TIMEOUT 600 SKIP_RETURN_CODE 77)
 endif()
endif()

# NO FLOATING-POINT CONTRACTION in velo's own GNU / Clang build: every compile
# command carries -ffp-contract=off (the top-level CMakeLists.txt), since a
# fused multiply-add rounds `a * b + c` once where the VM rounds twice and gcc
# in GNU mode ignores the source pragma (velo/lang/fp_contract.h).
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang" AND NOT MSVC)
    add_test(
        NAME fp_contract_flags
        COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_fp_contract_flags.sh
                ${CMAKE_BINARY_DIR}/compile_commands.json
    )
    set_tests_properties(fp_contract_flags PROPERTIES TIMEOUT 120)
endif()
add_test(
    NAME fp_contract_flags_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_fp_contract_flags_selftest.sh
)
set_tests_properties(fp_contract_flags_tooling PROPERTIES TIMEOUT 120)
