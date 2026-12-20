/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file lang_typecheck_harness.h
 * @brief Shared helpers of the test_lang_typecheck_* binaries.
 *
 * The checker is a shared front-end pass run before both backends; these
 * helpers lex, parse and check a program (or a tests/lang_cases/typecheck/
 * case) and return the checker code: VELO_ERROR_LANG_TYPE for a type
 * conflict, VELO_ERROR_LANG_NAME for an unbound name or unknown task.
 *
 * Each helper is documented at its definition in lang_typecheck_harness.c.
 */

#ifndef VELO_TESTS_LANG_TYPECHECK_HARNESS_H
#define VELO_TESTS_LANG_TYPECHECK_HARNESS_H

#include "velo/lang/diag.h"
#include "velo/types.h"

velo_error_code_t tc_src(const char *src);

velo_error_code_t tc(const char *src0);

velo_error_code_t tc_case(const char *group, const char *name);

velo_error_code_t tc_case_loaded(const char *group, const char *name);

velo_error_code_t tc_case_loaded_types(const char *group, const char *name);

velo_error_code_t tc_case_loaded_msg(const char *group, const char *name,
                                     const char *want);

velo_error_code_t tc_case_loaded_diags(const char *group, const char *name,
                                       velo_lang_diag_list_t *diags);

velo_error_code_t tc_case_diags(const char *group, const char *name,
                                velo_lang_diag_list_t *diags,
                                const velo_lang_diag_policy_t *policy);

velo_error_code_t tc_case_types(const char *group, const char *name);

velo_error_code_t tc_case_types_msg(const char *group, const char *name,
                                    const char *want);

velo_error_code_t tc_case_types_msg_without(const char *group, const char *name,
                                            const char *want,
                                            const char *forbid);

velo_error_code_t tc_raw(const char *src);

velo_error_code_t tc_strict(const char *src0);

void assert_check_is_idempotent(const char *group, const char *name);

velo_error_code_t tc_defer_wait_case(const char *name, const char *want,
                                     int line);

#endif
