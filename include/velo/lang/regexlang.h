/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file regexlang.h
 * @brief The `regex` stdlib module's natives at velo's boundary types.
 *
 * The engine is velo/formats/regex.h's one-call `velo_regex_*` wrappers,
 * whose PATTERN is a NUL-terminated string. A velo `str` is a span, not
 * NUL-terminated, so each function here copies a PATTERN span to a C string
 * first (a pattern with an embedded NUL ends there; write `\x00`). A match's
 * TEXT is passed by pointer and length, never copied: a NUL in it is a byte.
 * The `_bytes` forms are what the VM's registry rows call; the `velo_cgstr`
 * forms are what the emitted C calls, so both backends run one C core.
 */
#ifndef VELO_LANG_REGEXLANG_H
#define VELO_LANG_REGEXLANG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/arena.h"  /* velo_arena_t: the result string's arena */
#include "velo/config.h" /* VELO_CONFIG_REGEX_MAX_GROUPS */
#include "velo/types.h"  /* velo_error_code_t */

struct velo_cgstr;

/** @brief The number of capturing groups of @p pattern compiled under
 *  @p max_program instructions (0: @ref VELO_CONFIG_REGEX_MAX_PROGRAM); 0 if
 *  it does not compile. */
int64_t velo_regexlang_group_count_bytes(const char *pattern,
                                         size_t pattern_len,
                                         int64_t max_program);

/** @brief The byte offset at which @p pattern stops compiling under
 *  @p max_program instructions (0: @ref VELO_CONFIG_REGEX_MAX_PROGRAM), or -1
 *  when it compiles (0 when a copy runs out of memory). */
int64_t velo_regexlang_error_pos_bytes(const char *pattern, size_t pattern_len,
                                       int64_t max_program);

/** @brief The rule @p pattern breaks at @ref velo_regexlang_error_pos_bytes
 *  (static text), or "" when it compiles. */
const char *velo_regexlang_error_rule_bytes(const char *pattern,
                                            size_t pattern_len,
                                            int64_t max_program);

/** @brief Room for @ref velo_regexlang_run_bytes's answer: a letter, then
 *  every group's two offsets, each at most 20 digits and a sign, a blank
 *  before each; a budget carried in as a negative step count adds the
 *  steps left and a blank in front. */
#define VELO_REGEXLANG_RUN_TEXT_MAX                                            \
    (24 + 2 + 2 * VELO_CONFIG_REGEX_MAX_GROUPS * 22)

/** @brief @ref velo_regex_run of @p pattern over @p text in @p mode (a
 *  @ref velo_regex_run_mode_t) as text into @p out: "M" and, but for SEARCH,
 *  " <start> <end>" per group (group 0 first, -1 -1 for a group that did not
 *  take part) on a match; "N" on none; "E" when the pattern does not compile
 *  under @p max_program; "B <steps>" when the match spent its step budget
 *  (@p max_steps, 0 the default); "F <code>" when the matcher failed
 *  otherwise (the velo_error_code_t: a copy or a work list ran out of
 *  memory, or @p mode is out of range). Returns its length (0 only when
 *  @p cap is too small). The pattern ends at an embedded NUL; the text does
 *  not. */
size_t velo_regexlang_run_bytes(const char *pattern, size_t pattern_len,
                                const char *text, size_t text_len, int64_t mode,
                                int64_t from, int64_t max_program,
                                int64_t max_steps, char *out, size_t cap);

/** @brief `regex._run_text` at a park site (velo/lang/cgoffload.h, a row of
 *  park kind VELO_NAT_PARK_REGEX): the match of
 *  @ref velo_regexlang_run_bytes as a context its task runs in quanta
 *  (@ref velo_regexlang_run_step), yielding between two, then reads
 *  (@ref velo_regexlang_run_finish_bytes) and frees
 *  (@ref velo_regexlang_run_free). It begins with a
 *  velo_lang_offload_head_t. NULL, with @p err set, only when memory runs
 *  out; any other failure is the answer's. @p text is borrowed: it must stay
 *  valid until the context is freed. */
void *velo_regexlang_run_prepare_bytes(const char *pattern, size_t pattern_len,
                                       const char *text, size_t text_len,
                                       int64_t mode, int64_t from,
                                       int64_t max_program, int64_t max_steps,
                                       velo_error_code_t *err);

/** @brief Runs the match of a @ref velo_regexlang_run_prepare_bytes context
 *  for about @ref VELO_CONFIG_REGEX_YIELD_STEPS thread-steps; true once it
 *  is done (NULL too). */
bool velo_regexlang_run_step(void *ctx);

/** @brief The answer of a done context, as @ref velo_regexlang_run_bytes
 *  writes it: the same text for the same match, however it was cut. */
size_t velo_regexlang_run_finish_bytes(const void *ctx, char *out, size_t cap);

/** @brief Frees a @ref velo_regexlang_run_prepare_bytes context, done or
 *  not (NULL-safe). */
void velo_regexlang_run_free(void *ctx);

/** @brief `regex._run_text` at a park site, the emitted C's prepare: see
 *  @ref velo_regexlang_run_prepare_bytes. */
void *velo_regexlang_run_prepare(struct velo_cgstr *pattern,
                                 struct velo_cgstr *text, int64_t mode,
                                 int64_t from, int64_t max_program,
                                 int64_t max_steps,
                                 velo_error_code_t *velo__err);

/** @brief The emitted C's finish: @ref velo_regexlang_run_finish_bytes,
 *  minted in @p velo__arena. */
struct velo_cgstr *velo_regexlang_run_finish(velo_arena_t *velo__arena,
                                             void *ctx);

/** @brief `regex._line_budget`: @ref velo_regex_run_line_budget for @p text's
 *  length (what a carried StepBudget over it starts with). */
int64_t velo_regexlang_line_budget(struct velo_cgstr *text, int64_t max_steps);

/** @brief `regex._group_count`: see @ref velo_regexlang_group_count_bytes. */
int64_t velo_regexlang_group_count(struct velo_cgstr *pattern,
                                   int64_t max_program);

/** @brief `regex._error_pos`: see @ref velo_regexlang_error_pos_bytes. */
int64_t velo_regexlang_error_pos(struct velo_cgstr *pattern,
                                 int64_t max_program);

/** @brief `regex._error_rule`: see @ref velo_regexlang_error_rule_bytes,
 *  minted in @p velo__arena. */
struct velo_cgstr *velo_regexlang_error_rule(velo_arena_t *velo__arena,
                                             struct velo_cgstr *pattern,
                                             int64_t max_program);

/** @brief `regex._run`: see @ref velo_regexlang_run_bytes, minted in
 *  @p velo__arena. */
struct velo_cgstr *velo_regexlang_run(velo_arena_t *velo__arena,
                                      struct velo_cgstr *pattern,
                                      struct velo_cgstr *text, int64_t mode,
                                      int64_t from, int64_t max_program,
                                      int64_t max_steps);

#endif /* VELO_LANG_REGEXLANG_H */
