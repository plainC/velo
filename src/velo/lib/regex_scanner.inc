/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file regex_scanner.inc
 * @brief The multi-rule scanner (@ref velo_regex_scanner_compile,
 *        @ref velo_regex_scan): every rule compiled into one automaton, the
 *        earliest rule winning a tie. Compiled through regex.c's translation
 *        unit: it drives the pattern compiler and the Pike VM, which stay
 *        static there.
 *
 * Needs from the parent, before the include: <stdlib.h> (calloc, malloc,
 * free), velo/formats/regex.h, rx_compiler_t, rx_frag_t, rx_compiler_alloc,
 * rx_compiler_finish, rx_emit, rx_alt, rx_fail, rx_hole_patch and
 * rx_run_buffer.
 */
#ifndef VELO_REGEX_C_FRAGMENT
#error "include only from regex.c"
#endif

/* ========================================================================== */
/* Multi-rule scanner (lexer)                                                 */
/* ========================================================================== */

struct velo_regex_scanner {
    velo_regex_t program; /**< Combined automaton over all rules. */
};

velo_error_code_t
velo_regex_scanner_compile(const velo_regex_rule_t *rules, size_t rule_count,
                           velo_regex_scanner_t **out_scanner)
{
    if (out_scanner) {
        *out_scanner = NULL;
    }
    if (!rules || rule_count == 0 || !out_scanner) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }

    rx_compiler_t c;
    velo_error_code_t e = rx_compiler_alloc(&c);
    if (e != VELO_SUCCESS) {
        return e;
    }
    c.no_capture = 1; /* scanner rules group but do not capture */

    int32_t *starts = calloc(rule_count, sizeof(int32_t));
    if (!starts) {
        free(c.code);
        free(c.holes);
        return VELO_ERROR_OUT_OF_MEMORY;
    }

    /* Index 0 is the entry: a JUMP into the rule-selection SPLIT tree. */
    int32_t entry_jump = rx_emit(&c, VELO_RE_JUMP);

    for (size_t i = 0; i < rule_count && !c.error; i++) {
        c.src = rules[i].pattern;
        c.pos = 0;
        c.len = rules[i].pattern_len;

        rx_frag_t f = rx_alt(&c);
        if (!c.error && c.pos != c.len) {
            rx_fail(&c, VELO_ERROR_REGEX_SYNTAX, "unbalanced ')'");
        }
        if (c.error) {
            break;
        }
        int32_t m = rx_emit(&c, VELO_RE_MATCH);
        if (c.error) {
            break;
        }
        c.code[m].ch = rules[i].token;
        c.code[m].x = (int32_t)i; /* priority: earlier rule wins ties */
        rx_hole_patch(&c, f.out, m);
        starts[i] = f.start;
    }

    if (!c.error) {
        /* Right-leaning SPLIT chain; rule 0 is the highest priority branch. */
        int32_t entry = starts[rule_count - 1];
        for (size_t i = rule_count - 1; i-- > 0;) {
            int32_t s = rx_emit(&c, VELO_RE_SPLIT);
            if (c.error) {
                break;
            }
            c.code[s].x = starts[i];
            c.code[s].y = entry;
            entry = s;
        }
        if (!c.error) {
            c.code[entry_jump].x = entry;
        }
    }

    free(starts);
    free(c.holes);

    if (c.error) {
        free(c.code);
        return c.error;
    }

    velo_regex_scanner_t *scanner = malloc(sizeof(*scanner));
    if (!scanner) {
        free(c.code);
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    velo_regex_t *prog = NULL;
    e = rx_compiler_finish(&c, &prog);
    if (e != VELO_SUCCESS) {
        free(scanner);
        return e;
    }
    scanner->program = *prog;
    free(prog); /* keep the code buffer; drop the wrapper */
    *out_scanner = scanner;
    return VELO_SUCCESS;
}

void
velo_regex_scanner_destroy(velo_regex_scanner_t *scanner)
{
    if (!scanner) {
        return;
    }
    free(scanner->program.code);
    free(scanner);
}

velo_error_code_t
velo_regex_scan(const velo_regex_scanner_t *scanner, const char *text,
                size_t len, size_t offset, velo_regex_token_t *out)
{
    if (!scanner || !text || !out || offset > len) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }

    bool matched = false;
    size_t end = 0;
    int token = 0;
    velo_error_code_t e = rx_run_buffer(
        scanner->program.code, scanner->program.size, scanner->program.icase,
        scanner->program.ngroups, text + offset, len - offset, NULL, &matched,
        &end, &token, 0, -1, NULL, false);
    if (e != VELO_SUCCESS) {
        return e;
    }

    out->matched = matched;
    out->token = matched ? token : 0;
    out->length = matched ? end : 0;
    return VELO_SUCCESS;
}
