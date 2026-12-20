# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# System rows: the formatter's lexer parity, roundtrip, rules, token
# preservation and in-place gates.
# Included from the if(UNIX) block of tests/system/CMakeLists.txt (UNIX-only
# rows); shares its variables and directory scope.

# velofmt's velo-written lexer must match the C lexer token-for-token over
# the whole corpus (see tools/velofmt_parity.sh for the normalization).
add_test(
    NAME velofmt_lexer_parity
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/velofmt_parity.sh
            $<TARGET_FILE:velo> ${CMAKE_SOURCE_DIR}
)
set_tests_properties(velofmt_lexer_parity PROPERTIES TIMEOUT 900)

# The reprinter must reproduce every cleanly-lexing corpus file
# byte-identically and refuse the lex-error fixtures (see
# tools/velofmt_roundtrip.sh).
add_test(
    NAME velofmt_roundtrip
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/velofmt_roundtrip.sh
            $<TARGET_FILE:velo> ${CMAKE_SOURCE_DIR}
)
set_tests_properties(velofmt_roundtrip PROPERTIES SKIP_RETURN_CODE 77
                     TIMEOUT 900)

# The formatting rules: each tests/fmt_cases/<n>.velo (non-canonical)
# must produce exactly <n>.expected, idempotently (see
# tools/velofmt_rules.sh).
add_test(
    NAME velofmt_rules
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/velofmt_rules.sh
            $<TARGET_FILE:velo> ${CMAKE_SOURCE_DIR}
)
set_tests_properties(velofmt_rules PROPERTIES SKIP_RETURN_CODE 77
                     TIMEOUT 900)

# Token preservation: the formatter must never change the token stream,
# only its layout. dump(x) and dump(fmt(x)) must agree on the (KIND,
# lexeme) sequence for every cleanly-lexing corpus + fmt_cases file
# (positions stripped; see tools/velofmt_preserve.sh). This is the real
# invariant behind the byte-identity roundtrip gate.
add_test(
    NAME velofmt_preserve
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/velofmt_preserve.sh
            $<TARGET_FILE:velo> ${CMAKE_SOURCE_DIR}
)
set_tests_properties(velofmt_preserve PROPERTIES SKIP_RETURN_CODE 77
                     TIMEOUT 900)

# `-i`: format-in-place. Four properties (see tools/velofmt_inplace.sh):
# rewrite + idempotence on a valid file, the anti-clobber guarantee on a
# file that does not lex (byte-for-byte unchanged, nonzero exit), a clean
# refusal for `-i` with no file arguments (no stdin to rewrite), and a
# regression guard that a plain file argument still goes to stdout.
add_test(
    NAME velofmt_inplace
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/velofmt_inplace.sh
            $<TARGET_FILE:velo> ${CMAKE_SOURCE_DIR}
)
set_tests_properties(velofmt_inplace PROPERTIES SKIP_RETURN_CODE 77
                     TIMEOUT 900)

# The gates above must FAIL on a nonexistent velo binary (and parity on
# an empty dump): empty == empty must not pass them.
add_test(
    NAME velofmt_gates_tooling
    COMMAND sh ${CMAKE_SOURCE_DIR}/tools/velofmt_gates_selftest.sh
)
set_tests_properties(velofmt_gates_tooling PROPERTIES TIMEOUT 600)
