# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# System rows: checked-in generated units match their source, docs, determinism.
# Included from the if(UNIX) block of tests/system/CMakeLists.txt (UNIX-only
# rows); shares its variables and directory scope.

# A CHECKED-IN GENERATED UNIT MUST MATCH ITS SOURCE. The compiler passes
# written in velo (src/velo/lang/passes/, an `--emit-lib` PAIR,
# `<x>.gen.c` + `<x>.gen.h`, linked into velo_lang; docs/lang/passes.md)
# are checked in because the compiler needs them to compile anything
# (docs/two-stage-build.md, "Stays checked in"). Nothing else in the tree
# reads the .velo again, so without this an edited source, or a codegen
# fix, leaves the binary compiling yesterday's C under a green ladder.
# Re-emits with the just-built velo and diffs; emission is
# byte-deterministic (measured), and the script's header records what to
# do if that ever stops being true. It SCANS the directory for every
# `*.gen.c`, so a second pass is gated the moment it exists. The shell and
# its command modules are no longer checked in: the build emits them
# (two_stage_build below).
add_test(
    NAME passes_generated_fresh
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_gen_fresh.sh
            $<TARGET_FILE:velo> ${CMAKE_SOURCE_DIR}/src/velo/lang/passes
)
set_tests_properties(passes_generated_fresh PROPERTIES TIMEOUT 600)

# THE TWO-STAGE BUILD WORKS FROM A CLEAN DIRECTORY (docs/two-stage-build.md):
# velo_stage1 emits the shell and its command modules, and `velo` links
# them. An incremental build cannot see a missing ordering edge, so this
# configures and builds `velo` in a fresh scratch directory and runs one
# shell line through it; it also refuses a checked-in modules/*/*.gen.c.
add_test(
    NAME two_stage_build
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_two_stage_build.sh
            ${CMAKE_SOURCE_DIR}
)
set_tests_properties(two_stage_build PROPERTIES TIMEOUT 900 PROCESSORS 4)

# ...and its self-test, on the cases_gate_tooling pattern: a new gate is a
# claim until its bug is replanted — here specifically for `--fix` (gitea
# #318), the WRITE half of check_gen_fresh.sh that the real gate
# invocation above never exercises (it never passes --fix), so without
# this it would be an unpinned code path. A fake `velo` (one line: echo
# the `--emit-module` argument's own content) stands in for the real
# binary, so this needs no build and never reads or writes modules/ —
# entirely a throwaway corpus under mktemp. Since gitea #350 S6 it is
# also the pin of the gate's two-output `--emit-lib` arm's REFUSALS (a
# `.gen.c` + `.gen.h` pair; a stale header alone must fail); the real
# gate above has exercised that arm's fresh path on
# src/velo/lang/passes/ since #351 checked the first pair in.
add_test(
    NAME check_gen_fresh_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_gen_fresh_selftest.sh
)
set_tests_properties(check_gen_fresh_tooling PROPERTIES TIMEOUT 600)

# A CHECKED-IN GENERATED CODEGEN TABLE MUST MATCH ITS SPEC (gitea #324 S1,
# docs/codegen-tables.md). Sibling to passes_generated_fresh on the
# exact same shape (a checked-in generated unit is gated the moment it
# exists, re-emit-and-diff with the just-built velo) but its own script
# because the pairing here comes from a MANIFEST
# (tools/tables/manifest.txt) rather than a directory scan: a table's
# spec lives under tools/tables/ and its generated output lives beside
# whichever hand-written C `#include`s it, so there is no path-suffix
# transform from one to the other the way `<x>.velo` -> `<x>.gen.c` is.
add_test(
    NAME codegen_tables_generated_fresh
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_table_gen_fresh.sh
            $<TARGET_FILE:velo>
            ${CMAKE_SOURCE_DIR}/tools/tables/manifest.txt
)
set_tests_properties(codegen_tables_generated_fresh PROPERTIES TIMEOUT 600)

# THE PRELUDE'S TOKEN TABLE MATCHES THE PRELUDE: the checked-in
# src/velo/lang/prelude_tokens.gen.c is what the just-built generator
# writes from the embedded prelude.velo (a cross build has no generator).
if(TARGET velo_prelude_tokens_gen)
    add_test(
        NAME prelude_tokens_generated_fresh
        COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_prelude_tokens_fresh.sh
                $<TARGET_FILE:velo_prelude_tokens_gen>
    )
    set_tests_properties(prelude_tokens_generated_fresh PROPERTIES
                         TIMEOUT 300)
endif()

# A CHECKED-IN GENERATED DOC MUST MATCH ITS SOURCE (gitea #815): every row
# of tools/docgen/manifest.txt is a page and the generator that writes it.
add_test(
    NAME docgen_fresh
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_docgen_fresh.sh
            --velo $<TARGET_FILE:velo> ${CMAKE_SOURCE_DIR}
)
set_tests_properties(docgen_fresh PROPERTIES TIMEOUT 300
                     SKIP_RETURN_CODE 77)
add_test(
    NAME docgen_fresh_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_docgen_fresh_selftest.sh
)
set_tests_properties(docgen_fresh_tooling PROPERTIES TIMEOUT 300)
add_test(
    NAME docgen_api_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/docgen/api_selftest.sh
)
set_tests_properties(docgen_api_tooling PROPERTIES TIMEOUT 300)

# The display-width table is what its Python generator writes.
add_test(
    NAME term_width_fresh
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_term_width_fresh.sh
            ${CMAKE_SOURCE_DIR}
)
set_tests_properties(term_width_fresh PROPERTIES TIMEOUT 300
                     SKIP_RETURN_CODE 77)

# The Bible index exporter (gitea #956): tools/bible_export_index.py on the
# checked-in tiny checkpoint writes exactly the checked-in index and its
# --check agrees. Needs torch and safetensors (VELO_BIBLE_PYTHON names an
# interpreter that has them); without them the script exits 77 and the case
# SKIPS (no ladder sets it: run it by hand).
if(Python3_Interpreter_FOUND)
    add_test(
        NAME bible_export_index
        COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_SOURCE_DIR}/tools/bible_export_selftest.py
    )
    set_tests_properties(bible_export_index PROPERTIES TIMEOUT 300
                         SKIP_RETURN_CODE 77)
endif()

# ...and its self-test, on the cases_gate_tooling pattern: a new gate is a
# claim until its bug is replanted. A fake `velo` (one line: cat the spec
# argument back out) stands in for the real binary, so this needs no
# build and never reads or writes the real tools/tables/ or
# src/velo/lang/ tree -- entirely a throwaway corpus under mktemp.
add_test(
    NAME check_table_gen_fresh_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_table_gen_fresh_selftest.sh
)
set_tests_properties(check_table_gen_fresh_tooling PROPERTIES TIMEOUT 600)

# THE EMITTER'S OUTPUT IS BYTE-DETERMINISTIC BY CONSTRUCTION (gitea #233):
# no formatting pass, no tool on PATH, no env var, no temp file shapes
# `--emit-c`/`--emit-lib`/`--emit-module`'s text — the C-AST printer's own
# output IS the generated C, unconditionally. This gate proves it rather
# than trusting the claim: it emits a handful of representative programs
# (one with `@extern`, one with generator lowering, one `--emit-module`
# unit) twice — once with the ambient PATH, once with PATH scrubbed to
# somewhere nothing resolves — and byte-compares. See the script's own
# header for why PATH=/nonexistent is a real test here and not a vacuous
# one.
add_test(
    NAME emit_deterministic
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_emit_deterministic.sh
            $<TARGET_FILE:velo> ${CMAKE_SOURCE_DIR}
)
set_tests_properties(emit_deterministic PROPERTIES TIMEOUT 600)

# The gate above must FAIL on an emitter that prints nothing (empty ==
# empty must not pass).
add_test(
    NAME emit_deterministic_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/emit_deterministic_selftest.sh
            $<TARGET_FILE:velo> ${CMAKE_SOURCE_DIR}
)
set_tests_properties(emit_deterministic_tooling PROPERTIES TIMEOUT 600)

