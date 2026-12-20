/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/lang/regexlang.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h> /* snprintf */
#include <stdlib.h>
#include <string.h>

#include "velo/formats/regex.h"
#include "velo/lang/cgobj.h"     /* velo_cgstr's layout, velo_cgstr_dup */
#include "velo/lang/cgoffload.h" /* velo_lang_offload_head_t */

/* A NUL-terminated heap copy of a span; NULL when out of memory. */
static char *
span_dup(const char *bytes, size_t len)
{
    char *s = malloc(len + 1);
    if (s != NULL) {
        if (len > 0) {
            memcpy(s, bytes, len);
        }
        s[len] = '\0';
    }
    return s;
}

static const char *
str_bytes(const struct velo_cgstr *s)
{
    return s != NULL && s->velo__bytes != NULL ? s->velo__bytes : "";
}

static size_t
str_len(const struct velo_cgstr *s)
{
    return s != NULL && s->velo__bytes != NULL ? (size_t)s->velo__len : 0;
}

int64_t
velo_regexlang_group_count_bytes(const char *pattern, size_t pattern_len,
                                 int64_t max_program)
{
    char *p = span_dup(pattern, pattern_len);
    int64_t r = p != NULL ? velo_regex_group_count_limited(p, max_program) : 0;
    free(p);
    return r;
}

/* velo_regex_check over a NUL-terminated copy (a pattern with an embedded NUL
 * ends there, as every other row reads it); false when it compiles. */
static bool
pattern_error(const char *pattern, size_t pattern_len, int64_t max_program,
              velo_regex_syntax_error_t *out)
{
    char *p = span_dup(pattern, pattern_len);
    if (p == NULL) {
        *out = (velo_regex_syntax_error_t){0, "out of memory"};
        return true;
    }
    bool bad = velo_regex_check_limited(p, strlen(p), max_program, out) !=
               VELO_SUCCESS;
    free(p);
    return bad;
}

int64_t
velo_regexlang_error_pos_bytes(const char *pattern, size_t pattern_len,
                               int64_t max_program)
{
    velo_regex_syntax_error_t e;
    return pattern_error(pattern, pattern_len, max_program, &e)
               ? (int64_t)e.offset
               : -1;
}

const char *
velo_regexlang_error_rule_bytes(const char *pattern, size_t pattern_len,
                                int64_t max_program)
{
    velo_regex_syntax_error_t e;
    return pattern_error(pattern, pattern_len, max_program, &e) ? e.rule : "";
}

/* The answer text of velo_regexlang_run_bytes for a match that ended in
 * @p e, with @p groups spans in @p spans. A budget of EXACTLY -max_steps
 * (max_steps < 0, velo_regex_run_budget) answers "<left> " first, what is
 * left of it after this match. */
static size_t
run_text(velo_error_code_t e, int64_t mode, int64_t max_steps, size_t text_len,
         int64_t left, const int64_t *spans, int64_t groups, char *out,
         size_t cap)
{
    int w = 0;
    if (max_steps < 0) {
        w = snprintf(out, cap, "%lld ", (long long)left);
        if (w < 0 || (size_t)w >= cap) {
            return 0;
        }
    }
    size_t len = (size_t)w;
    char *at = out + len;
    size_t room = cap - len;
    if (e == VELO_ERROR_REGEX_STEP_BUDGET) {
        w = snprintf(at, room, "B %lld",
                     (long long)velo_regex_run_budget(max_steps, text_len));
    } else if (e == VELO_ERROR_REGEX_SYNTAX) {
        w = snprintf(at, room, "E");
    } else if (e != VELO_SUCCESS) {
        w = snprintf(at, room, "F %d", (int)e);
    } else if (groups == 0) {
        w = snprintf(at, room, "N");
    } else {
        w = snprintf(at, room, "M");
    }
    if (w < 0 || (size_t)w >= room) {
        return 0;
    }
    len += (size_t)w;
    for (int64_t i = 0;
         e == VELO_SUCCESS && mode != VELO_REGEX_RUN_SEARCH && i < 2 * groups;
         i++) {
        w = snprintf(out + len, cap - len, " %lld", (long long)spans[i]);
        if (w < 0 || (size_t)w >= cap - len) {
            return 0;
        }
        len += (size_t)w;
    }
    return len;
}

static bool
mode_ok(int64_t mode)
{
    return mode >= VELO_REGEX_RUN_SEARCH && mode <= VELO_REGEX_RUN_LEFTMOST;
}

size_t
velo_regexlang_run_bytes(const char *pattern, size_t pattern_len,
                         const char *text, size_t text_len, int64_t mode,
                         int64_t from, int64_t max_program, int64_t max_steps,
                         char *out, size_t cap)
{
    char *p = span_dup(pattern, pattern_len);
    int64_t spans[2 * VELO_CONFIG_REGEX_MAX_GROUPS];
    int64_t groups = 0;
    velo_error_code_t e = VELO_ERROR_OUT_OF_MEMORY;
    int64_t left = 0;
    if (!mode_ok(mode)) {
        e = VELO_ERROR_INVALID_ARGUMENT;
    } else if (p != NULL) {
        e = velo_regex_run_left_n(
            p, text, text_len, (velo_regex_run_mode_t)mode, from, max_program,
            max_steps, spans, sizeof spans / sizeof spans[0], &groups, &left);
    }
    free(p);
    return run_text(e, mode, max_steps, text_len, left, spans, groups, out,
                    cap);
}

/* A `regex._run_text` call at a park site: the pattern copy it holds, the
 * record, and why there is none. The text is the velo string's own bytes, which
 * the parked task keeps alive until `run_free`; the record never reads it after
 * that. */
typedef struct {
    velo_lang_offload_head_t head; /* done: the match has ended */
    char *pattern;
    int64_t mode;
    int64_t max_steps;
    size_t text_len;
    velo_regex_run_t *run; /* NULL when @c rc says why */
    velo_error_code_t rc;
} regexlang_run_t;

VELO_LANG_OFFLOAD_CTX_CHECK(regexlang_run_t);

void *
velo_regexlang_run_prepare_bytes(const char *pattern, size_t pattern_len,
                                 const char *text, size_t text_len,
                                 int64_t mode, int64_t from,
                                 int64_t max_program, int64_t max_steps,
                                 velo_error_code_t *err)
{
    regexlang_run_t *c = calloc(1, sizeof *c);
    if (c == NULL) {
        *err = VELO_ERROR_OUT_OF_MEMORY;
        return NULL;
    }
    c->mode = mode;
    c->max_steps = max_steps;
    c->text_len = text_len;
    c->pattern = span_dup(pattern, pattern_len);
    if (!mode_ok(mode)) {
        c->rc = VELO_ERROR_INVALID_ARGUMENT;
    } else if (c->pattern == NULL) {
        c->rc = VELO_ERROR_OUT_OF_MEMORY;
    } else {
        c->rc = velo_regex_run_create_n(c->pattern, text, text_len,
                                        (velo_regex_run_mode_t)mode, from,
                                        max_program, max_steps, &c->run);
    }
    c->head.done = c->run == NULL;
    return c;
}

bool
velo_regexlang_run_step(void *ctx)
{
    regexlang_run_t *c = ctx;
    if (c == NULL) {
        return true;
    }
    if (!c->head.done) {
        c->head.done =
            velo_regex_run_step(c->run, VELO_CONFIG_REGEX_YIELD_STEPS);
    }
    return c->head.done;
}

size_t
velo_regexlang_run_finish_bytes(const void *ctx, char *out, size_t cap)
{
    const regexlang_run_t *c = ctx;
    if (c == NULL) {
        return run_text(VELO_ERROR_OUT_OF_MEMORY, 0, 0, 0, 0, NULL, 0, out,
                        cap);
    }
    int64_t spans[2 * VELO_CONFIG_REGEX_MAX_GROUPS];
    int64_t groups = 0;
    velo_error_code_t e =
        c->run == NULL
            ? c->rc
            : velo_regex_run_result(c->run, spans,
                                    sizeof spans / sizeof spans[0], &groups);
    return run_text(e, c->mode, c->max_steps, c->text_len,
                    velo_regex_run_budget_left(c->run), spans, groups, out,
                    cap);
}

void
velo_regexlang_run_free(void *ctx)
{
    regexlang_run_t *c = ctx;
    if (c == NULL) {
        return;
    }
    velo_regex_run_destroy(c->run);
    free(c->pattern);
    free(c);
}

int64_t
velo_regexlang_line_budget(struct velo_cgstr *text, int64_t max_steps)
{
    return velo_regex_run_line_budget(max_steps, str_len(text));
}

int64_t
velo_regexlang_group_count(struct velo_cgstr *pattern, int64_t max_program)
{
    return velo_regexlang_group_count_bytes(str_bytes(pattern),
                                            str_len(pattern), max_program);
}

int64_t
velo_regexlang_error_pos(struct velo_cgstr *pattern, int64_t max_program)
{
    return velo_regexlang_error_pos_bytes(str_bytes(pattern), str_len(pattern),
                                          max_program);
}

struct velo_cgstr *
velo_regexlang_error_rule(velo_arena_t *velo__arena, struct velo_cgstr *pattern,
                          int64_t max_program)
{
    const char *r = velo_regexlang_error_rule_bytes(
        str_bytes(pattern), str_len(pattern), max_program);
    velo_cgstr out = {r, (int64_t)strlen(r)};
    return velo_cgstr_dup(velo__arena, &out);
}

struct velo_cgstr *
velo_regexlang_run(velo_arena_t *velo__arena, struct velo_cgstr *pattern,
                   struct velo_cgstr *text, int64_t mode, int64_t from,
                   int64_t max_program, int64_t max_steps)
{
    char buf[VELO_REGEXLANG_RUN_TEXT_MAX];
    size_t len = velo_regexlang_run_bytes(
        str_bytes(pattern), str_len(pattern), str_bytes(text), str_len(text),
        mode, from, max_program, max_steps, buf, sizeof buf);
    velo_cgstr out = {buf, (int64_t)len};
    return velo_cgstr_dup(velo__arena, &out);
}

void *
velo_regexlang_run_prepare(struct velo_cgstr *pattern, struct velo_cgstr *text,
                           int64_t mode, int64_t from, int64_t max_program,
                           int64_t max_steps, velo_error_code_t *velo__err)
{
    return velo_regexlang_run_prepare_bytes(
        str_bytes(pattern), str_len(pattern), str_bytes(text), str_len(text),
        mode, from, max_program, max_steps, velo__err);
}

struct velo_cgstr *
velo_regexlang_run_finish(velo_arena_t *velo__arena, void *ctx)
{
    char buf[VELO_REGEXLANG_RUN_TEXT_MAX];
    size_t len = velo_regexlang_run_finish_bytes(ctx, buf, sizeof buf);
    velo_cgstr out = {buf, (int64_t)len};
    return velo_cgstr_dup(velo__arena, &out);
}
