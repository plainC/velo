/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file regex.c
 * @brief Thompson/Pike NFA regular-expression engine.
 *
 * The compiler is a single-pass recursive descent that lowers a pattern into a
 * position-independent bytecode program; the Pike VM (@ref rx_vm_step) advances
 * a thread set one byte at a time and is shared by three front ends: the
 * streaming coroutine task (@ref velo_regex_matcher_run), the one-shot buffer
 * matcher (@ref velo_regex_exec), and the multi-rule scanner
 * (@ref velo_regex_scan). See @ref regex.h for the public contract.
 */

#include "velo/formats/regex.h"

#include <assert.h>
#include <ctype.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/core/thread.h" /* velo_spin_lock_wait */
#include "velo/macros.h"
#include "velo/task.h"
#include "velo/text_out.h"
#include "velo/types.h"

/* ========================================================================== */
/* Shared opcode metadata                                                     */
/* ========================================================================== */

/** Human-readable opcode names; index-aligned with @ref velo_regex_op_t. */
static const char *const rx_op_names[] = {
    "CHAR",           "ANY",       "RANGE", "DIGIT",     "NON_DIGIT",
    "WORD",           "NON_WORD",  "SPACE", "NON_SPACE", "CLASS_INCL",
    "CLASS_EXCL",     "CLASS_END", "MATCH", "JUMP",      "SPLIT",
    "GROUP_START",    "GROUP_END", "BOL",   "EOL",       "WORD_BOUND",
    "NOT_WORD_BOUND",
};

/**
 * @brief Tests whether @p c satisfies a single-byte predicate opcode.
 *
 * A NUL is an ordinary byte here: the text is bounded by its length, and a
 * thread that consumes at the end lands on a list nobody reads.
 */
static bool
rx_class_matches(velo_regex_op_t op, unsigned char c)
{
    switch (op) {
    case VELO_RE_ANY:
        return true;
    case VELO_RE_DIGIT:
        return isdigit(c) != 0;
    case VELO_RE_NON_DIGIT:
        return !isdigit(c);
    case VELO_RE_WORD:
        return isalnum(c) || c == '_';
    case VELO_RE_NON_WORD:
        return !(isalnum(c) || c == '_');
    case VELO_RE_SPACE:
        return isspace(c) != 0;
    case VELO_RE_NON_SPACE:
        return !isspace(c);
    default:
        return false;
    }
}

/* ========================================================================== */
/* Compiler                                                                   */
/* ========================================================================== */

/*
 * Single-pass recursive descent emitting bytecode via Thompson's construction.
 * Every instruction carries an explicit successor index in its @c x field (and
 * @c y for SPLIT), so control flow never depends on the physical order of
 * instructions — which is what lets alternation and quantifiers nest and chain
 * (groups up to RX_MAX_NESTING deep).
 *
 * Each parse routine returns a fragment: the index of its entry instruction
 * plus an "out list" of instruction fields whose successor is not yet known.
 * Composing fragments patches one fragment's out list onto the next fragment's
 * entry. The out list is a singly linked list whose nodes live in a side pool
 * — the 32-bit instruction fields are too narrow to thread a pointer through.
 */

/** Which instruction field a hole patches. Stored as an index + selector (not a
 * raw pointer) so the code buffer can be realloc'd as it grows without dangling
 * the outstanding holes. */
enum {
    RX_HOLE_X = 0, /**< Patches the instruction's @c x field. */
    RX_HOLE_Y = 1  /**< Patches the instruction's @c y field. */
};

/** A pending successor field awaiting patching, linked to the next pending. */
typedef struct {
    int32_t instr; /**< Instruction whose x/y field awaits patching. */
    uint8_t sel;   /**< Field selector: @c RX_HOLE_X or @c RX_HOLE_Y. */
    int next;      /**< Next node in the pool, or -1. */
    int tail;      /**< The list's last node; read only at the head. */
} rx_hole_t;

/** A compiled fragment: entry instruction + unresolved successor list. */
typedef struct {
    int32_t start; /**< Index of the fragment's entry instruction. */
    int out;       /**< Head of the out list (pool index), or -1. */
} rx_frag_t;

typedef struct {
    const char *src; /**< Pattern bytes. */
    size_t len;      /**< Pattern length. */
    size_t pos;      /**< Current scan position. */

    velo_regex_instr_t *code; /**< Bytecode buffer (grows on demand). */
    int32_t code_len;         /**< Instructions emitted so far. */
    int32_t code_cap;         /**< Allocated instruction slots. */
    int32_t max_program;      /**< Refuse a program larger than this. */
    int64_t work;             /**< Instructions emitted and atom bytes re-read,
                                   never rewound (RX_COMPILE_WORK_FACTOR). */
    int token_type;           /**< Token reported by the MATCH instruction. */

    rx_hole_t *holes; /**< Out-list node pool. */
    int holes_len;    /**< Nodes allocated from the pool. */
    int holes_cap;    /**< Pool capacity. */

    size_t atom_end; /**< End of the operand rx_repeat re-reads. */
    int next_group;  /**< Next capture group id to assign. */
    int depth;       /**< Groups open at the scan position (RX_MAX_NESTING). */
    int no_capture;  /**< When > 0, groups do not capture (scanner rules). */
    bool icase;      /**< Case-insensitive matching (set by @c (?i)). */

    velo_error_code_t error; /**< First error encountered, or VELO_SUCCESS. */
    size_t error_pos;        /**< Pattern offset @c error names. */
    const char *error_rule;  /**< Static text naming the broken rule. */
} rx_compiler_t;

/* A counted bound parses one copy of its operand, throws it away and parses
 * it again per replica, so a compile's work can grow far past the program it
 * keeps (`{0}` keeps nothing, a chain of `{1}` doubles per level). The work,
 * instructions emitted plus operand bytes re-read, is never rewound, and a
 * compile is refused once it passes this many times its program cap: compile
 * time stays linear in the cap whatever the pattern. */
#define RX_COMPILE_WORK_FACTOR 8

/* The largest per-compile cap: the buffer's doubling stays inside int32. */
#define RX_MAX_PROGRAM_LIMIT (INT32_C(1) << 30)

/** @brief Records the FIRST error, at pattern offset @p at, naming @p rule. */
static void
rx_fail_at(rx_compiler_t *c, velo_error_code_t code, size_t at,
           const char *rule)
{
    if (c->error == VELO_SUCCESS) {
        c->error = code;
        c->error_pos = at < c->len ? at : c->len;
        c->error_rule = rule;
    }
}

/** @brief rx_fail_at at the scan position. */
static void
rx_fail(rx_compiler_t *c, velo_error_code_t code, const char *rule)
{
    rx_fail_at(c, code, c->pos, rule);
}

/** @brief Returns the pattern byte at offset @p n, or 0 past the end. */
static int
rx_peek(const rx_compiler_t *c, size_t n)
{
    size_t i = c->pos + n;
    return (i < c->len) ? (unsigned char)c->src[i] : '\0';
}

/** @brief Emits an opcode and returns its index, or -1 on overflow. */
static int32_t
rx_emit(rx_compiler_t *c, velo_regex_op_t op)
{
    c->work++;
    if (c->code_len >= c->max_program ||
        c->work > RX_COMPILE_WORK_FACTOR * (int64_t)c->max_program) {
        rx_fail(c, VELO_ERROR_REGEX_PROGRAM_FULL, "pattern too large");
        return -1;
    }
    if (c->code_len >= c->code_cap) {
        int64_t want = (int64_t)c->code_cap * 2;
        int32_t newcap = want > INT32_MAX ? INT32_MAX : (int32_t)want;
        velo_regex_instr_t *grown =
            realloc(c->code, (size_t)newcap * sizeof(velo_regex_instr_t));
        if (grown == NULL) {
            rx_fail_at(c, VELO_ERROR_OUT_OF_MEMORY, 0, "out of memory");
            return -1;
        }
        /* Zero the freshly-grown slots: rx_emit sets only opcode, but the
         * fragment builders read x/y/ch fields the initial calloc zeroed. */
        memset(grown + c->code_cap, 0,
               (size_t)(newcap - c->code_cap) * sizeof(velo_regex_instr_t));
        c->code = grown;
        c->code_cap = newcap;
    }
    /* code_len is not monotonic — rx_quant REWINDS it (c->code_len =
     * saved_code) to rebuild a bounded `{n,m}` atom from scratch. That is still
     * safe: the value it rewinds to was READ from code_len before any emit, so
     * it can only be one this counter already held, and never below 0. */
    assert(c->code_len >= 0 && c->code_len < c->code_cap);
    int32_t i = c->code_len++;
    c->code[i].opcode = (uint8_t)op;
    return i;
}

/** @brief Creates a one-element out list patching @p instr's @p sel field;
 *         -1 on OOM. The pool grows on demand. */
static int
rx_hole(rx_compiler_t *c, int32_t instr, uint8_t sel)
{
    if (c->holes_len >= c->holes_cap) {
        int newcap = c->holes_cap * 2;
        rx_hole_t *grown =
            realloc(c->holes, (size_t)newcap * sizeof(rx_hole_t));
        if (grown == NULL) {
            rx_fail_at(c, VELO_ERROR_OUT_OF_MEMORY, 0, "out of memory");
            return -1;
        }
        c->holes = grown;
        c->holes_cap = newcap;
    }
    int n = c->holes_len++;
    c->holes[n].instr = instr;
    c->holes[n].sel = sel;
    c->holes[n].next = -1;
    c->holes[n].tail = n;
    return n;
}

/** @brief Concatenates two out lists and returns the combined head, in O(1):
 *  each list's head knows its tail, so a long alternation compiles in linear
 *  time. */
static int
rx_hole_join(rx_compiler_t *c, int a, int b)
{
    if (a < 0) {
        return b;
    }
    if (b >= 0) {
        c->holes[c->holes[a].tail].next = b;
        c->holes[a].tail = c->holes[b].tail;
    }
    return a;
}

/** @brief Patches every field in out list @p l to @p target. */
static void
rx_hole_patch(rx_compiler_t *c, int l, int32_t target)
{
    while (l >= 0) {
        velo_regex_instr_t *in = &c->code[c->holes[l].instr];
        int32_t *field = (c->holes[l].sel == RX_HOLE_X) ? &in->x : &in->y;
        *field = target;
        l = c->holes[l].next;
    }
}

static rx_frag_t rx_alt(rx_compiler_t *c);

/* How deep groups may nest: PCRE2's default parenthesis nesting limit. The
 * compiler recurses once per open group, so the bound keeps a hostile
 * pattern from exhausting the C stack. */
#define RX_MAX_NESTING 250

/** @brief The alternation inside a group whose '(' is at @p open_at, cursor
 *  past its opener; refused at that '(' past RX_MAX_NESTING open groups. */
static rx_frag_t
rx_group_alt(rx_compiler_t *c, size_t open_at)
{
    if (c->depth >= RX_MAX_NESTING) {
        rx_fail_at(c, VELO_ERROR_REGEX_SYNTAX, open_at,
                   "groups nested too deep");
        return (rx_frag_t){0, -1};
    }
    c->depth++;
    rx_frag_t inner = rx_alt(c);
    c->depth--;
    return inner;
}

/** @brief Is the escape \\@p e one this engine does not define? A letter or
 *         digit after a backslash that is no shorthand (@c \\d \\w \\s and
 *         their negations), assertion (@c \\b \\B, outside a class only),
 * control escape
 *         (@c \\n \\r \\t \\f) or @c \\xNN is refused, never matched as
 *         the plain letter: @c \\p{L} would otherwise match the text
 *         "p{L}". Punctuation escapes stay literals. */
static bool
rx_escape_unsupported(int e)
{
    bool alnum = (e >= 'a' && e <= 'z') || (e >= 'A' && e <= 'Z') ||
                 (e >= '0' && e <= '9');
    if (!alnum) {
        return false;
    }
    switch (e) {
    case 'd':
    case 'D':
    case 'w':
    case 'W':
    case 's':
    case 'S':
    case 'n':
    case 'r':
    case 'f':
    case 't':
    case 'b':
    case 'B':
    case 'x':
        return false;
    default:
        return true;
    }
}

/** @brief Maps an escaped byte to its opcode; literals report VELO_RE_CHAR. */
static velo_regex_op_t
rx_escape_op(int e, int32_t *literal)
{
    switch (e) {
    case 'd':
        return VELO_RE_DIGIT;
    case 'D':
        return VELO_RE_NON_DIGIT;
    case 'w':
        return VELO_RE_WORD;
    case 'W':
        return VELO_RE_NON_WORD;
    case 's':
        return VELO_RE_SPACE;
    case 'S':
        return VELO_RE_NON_SPACE;
    case 'n':
        *literal = '\n';
        return VELO_RE_CHAR;
    case 'r':
        *literal = '\r';
        return VELO_RE_CHAR;
    case 'f':
        *literal = '\f';
        return VELO_RE_CHAR;
    case 't':
        *literal = '\t';
        return VELO_RE_CHAR;
    default:
        /* Any other escaped byte (\\. \\+ \\\\ …) is a literal. */
        *literal = e;
        return VELO_RE_CHAR;
    }
}

/** @brief Concatenates fragment @p a before @p b. */
static rx_frag_t
rx_concat(rx_compiler_t *c, rx_frag_t a, rx_frag_t b)
{
    rx_hole_patch(c, a.out, b.start);
    rx_frag_t f = {a.start, b.out};
    return f;
}

/*
 * A SPLIT explores its @c x branch before @c y. For greedy quantifiers the body
 * goes in @c x (prefer matching more); for lazy quantifiers the exit goes in
 * @c x (prefer matching less). Each wrapper wires the body field to the operand
 * and returns the exit field as the fragment's dangling out.
 */

/** @brief Wraps @p a in a zero-or-more loop (@p lazy chooses laziness). */
static rx_frag_t
rx_wrap_star(rx_compiler_t *c, rx_frag_t a, bool lazy)
{
    int32_t s = rx_emit(c, VELO_RE_SPLIT);
    if (s < 0) {
        return a;
    }
    int32_t *body = lazy ? &c->code[s].y : &c->code[s].x;
    uint8_t exit_sel = lazy ? RX_HOLE_X : RX_HOLE_Y;
    *body = a.start;
    rx_hole_patch(c, a.out, s); /* body loops back to the split */
    rx_frag_t f = {s, rx_hole(c, s, exit_sel)};
    return f;
}

/** @brief Wraps @p a in a one-or-more loop (@p lazy chooses laziness). */
static rx_frag_t
rx_wrap_plus(rx_compiler_t *c, rx_frag_t a, bool lazy)
{
    int32_t s = rx_emit(c, VELO_RE_SPLIT);
    if (s < 0) {
        return a;
    }
    int32_t *body = lazy ? &c->code[s].y : &c->code[s].x;
    uint8_t exit_sel = lazy ? RX_HOLE_X : RX_HOLE_Y;
    *body = a.start;            /* loop back for another iteration */
    rx_hole_patch(c, a.out, s); /* after one body, re-evaluate the split */
    rx_frag_t f = {a.start, rx_hole(c, s, exit_sel)};
    return f;
}

/** @brief Wraps @p a in an optional (@p lazy chooses laziness). */
static rx_frag_t
rx_wrap_question(rx_compiler_t *c, rx_frag_t a, bool lazy)
{
    int32_t s = rx_emit(c, VELO_RE_SPLIT);
    if (s < 0) {
        return a;
    }
    int32_t *body = lazy ? &c->code[s].y : &c->code[s].x;
    uint8_t exit_sel = lazy ? RX_HOLE_X : RX_HOLE_Y;
    *body = a.start;
    rx_frag_t f = {s, rx_hole_join(c, a.out, rx_hole(c, s, exit_sel))};
    return f;
}

/** @brief Emits an empty (epsilon) fragment as a single JUMP. */
static rx_frag_t
rx_epsilon(rx_compiler_t *c)
{
    rx_frag_t f = {0, -1};
    int32_t j = rx_emit(c, VELO_RE_JUMP);
    if (j < 0) {
        return f;
    }
    f.start = j;
    f.out = rx_hole(c, j, RX_HOLE_X);
    return f;
}

/** @brief Returns the value of a hex digit, or -1 if @p ch is not one. */
static int
rx_hexval(int ch)
{
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }
    if (ch >= 'a' && ch <= 'f') {
        return ch - 'a' + 10;
    }
    if (ch >= 'A' && ch <= 'F') {
        return ch - 'A' + 10;
    }
    return -1;
}

/**
 * @brief Consumes one character-class element at the cursor.
 *
 * Reports either a predicate opcode (a class shorthand such as @c \\d) via
 * @p out_pred / @p out_op, or a literal byte via @p out_byte. Handles the
 * escapes @c \\xNN, @c \\n/\\r/\\t/\\f, the shorthands, and plain bytes.
 */
static void
rx_class_char(rx_compiler_t *c, bool *out_pred, velo_regex_op_t *out_op,
              int32_t *out_byte)
{
    *out_pred = false;
    *out_op = VELO_RE_CHAR;
    *out_byte = 0;

    if (rx_peek(c, 0) != '\\') {
        *out_byte = rx_peek(c, 0);
        c->pos += 1;
        return;
    }

    if (c->pos + 1 >= c->len) {
        rx_fail(c, VELO_ERROR_REGEX_SYNTAX, "trailing backslash");
        return;
    }
    int e = rx_peek(c, 1);
    if (e == 'x') {
        int h1 = rx_hexval(rx_peek(c, 2));
        int h2 = rx_hexval(rx_peek(c, 3));
        if (h1 < 0 || h2 < 0) {
            rx_fail(c, VELO_ERROR_REGEX_SYNTAX, "\\x needs two hex digits");
            return;
        }
        *out_byte = h1 * 16 + h2;
        c->pos += 4;
        return;
    }

    /* \b and \B are assertions: a class has no position to assert. */
    if (rx_escape_unsupported(e) || e == 'b' || e == 'B') {
        rx_fail(c, VELO_ERROR_REGEX_SYNTAX, "unsupported escape");
        return;
    }
    int32_t lit = 0;
    velo_regex_op_t op = rx_escape_op(e, &lit);
    c->pos += 2;
    if (op == VELO_RE_CHAR) {
        *out_byte = lit;
    } else {
        *out_pred = true;
        *out_op = op;
    }
}

/** @brief Parses a bracketed character class @c [...] or @c [^...]. */
static rx_frag_t
rx_class(rx_compiler_t *c)
{
    rx_frag_t f = {0, -1};
    size_t open_at = c->pos;
    c->pos += 1; /* '[' */
    bool exclusive = (rx_peek(c, 0) == '^');
    if (exclusive) {
        c->pos += 1;
    }

    int32_t cb = rx_emit(c, exclusive ? VELO_RE_CLASS_BEGIN_EXCLUSIVE
                                      : VELO_RE_CLASS_BEGIN_INCLUSIVE);
    if (cb < 0) {
        return f;
    }

    /* Members are emitted contiguously: the matcher walks them via pc+1 and,
     * on a match, jumps to the class exit recorded in code[cb].x. A ']' in
     * the first member's place is a member, as in Python, so `[]` and `[^]`
     * are unterminated. */
    bool first = true;
    while (first || rx_peek(c, 0) != ']') {
        first = false;
        if (c->pos >= c->len) {
            rx_fail_at(c, VELO_ERROR_REGEX_SYNTAX, open_at,
                       "unterminated character class");
            return f;
        }
        if (rx_peek(c, 0) == '[' || rx_peek(c, 0) == '(') {
            rx_fail(c, VELO_ERROR_REGEX_SYNTAX,
                    "'[' or '(' inside a character class");
            return f;
        }

        size_t lo_at = c->pos;
        bool lo_pred;
        velo_regex_op_t lo_op;
        int32_t lo;
        rx_class_char(c, &lo_pred, &lo_op, &lo);
        if (c->error) {
            return f;
        }

        /* A range needs a literal low endpoint, a '-', and a non-']' high. */
        if (!lo_pred && rx_peek(c, 0) == '-' && rx_peek(c, 1) != ']' &&
            c->pos + 1 < c->len) {
            c->pos += 1; /* consume '-' */
            bool hi_pred;
            velo_regex_op_t hi_op;
            int32_t hi;
            rx_class_char(c, &hi_pred, &hi_op, &hi);
            if (c->error) {
                return f;
            }
            if (hi_pred) {
                rx_fail_at(c, VELO_ERROR_REGEX_SYNTAX, lo_at,
                           "class range ending in a class escape");
                return f;
            }
            if (hi < lo) {
                rx_fail_at(c, VELO_ERROR_REGEX_SYNTAX, lo_at,
                           "reversed character range");
                return f;
            }
            int32_t m = rx_emit(c, VELO_RE_RANGE);
            if (m < 0) {
                return f;
            }
            c->code[m].ch = lo;
            c->code[m].ch2 = hi;
        } else if (lo_pred) {
            if (rx_emit(c, lo_op) < 0) {
                return f;
            }
        } else {
            int32_t m = rx_emit(c, VELO_RE_CHAR);
            if (m < 0) {
                return f;
            }
            c->code[m].ch = lo;
        }
    }
    c->pos += 1; /* ']' */
    /* The accept point for a NEGATED class: an EXCLUSIVE thread reaches it only
     * after every member mismatched, and consumes there (see rx_vm_step). An
     * INCLUSIVE thread that gets here matched no member and dies. */
    rx_emit(c, VELO_RE_CLASS_END);
    if (c->error) {
        return f;
    }

    f.start = cb;
    f.out = rx_hole(c, cb, RX_HOLE_X); /* class exit, patched by the caller */
    return f;
}

/** @brief Parses a single atom (group, class, '.', escape, or literal). */
static rx_frag_t
rx_atom(rx_compiler_t *c)
{
    rx_frag_t f = {0, -1};
    size_t open_at = c->pos;
    int ch0 = rx_peek(c, 0);

    if (ch0 == '(') {
        /* Extended groups: (?:…) non-capturing, (?i) case-insensitive flag. */
        if (rx_peek(c, 1) == '?') {
            if (rx_peek(c, 2) == ':') {
                c->pos += 3; /* "(?:" */
                rx_frag_t inner = rx_group_alt(c, open_at);
                if (c->error) {
                    return f;
                }
                if (rx_peek(c, 0) != ')') {
                    rx_fail_at(c, VELO_ERROR_REGEX_SYNTAX, open_at,
                               "missing ')'");
                    return f;
                }
                c->pos += 1; /* ')' */
                return inner;
            }
            if (rx_peek(c, 2) == 'i' && rx_peek(c, 3) == ')') {
                c->pos +=
                    4; /* "(?i)" — sets case-insensitive for the program */
                c->icase = true;
                return rx_epsilon(c);
            }
            rx_fail(c, VELO_ERROR_REGEX_SYNTAX,
                    "unsupported '(?' group (only '(?:' and '(?i)')");
            return f;
        }

        /* Non-capturing mode (the multi-rule scanner): the parentheses still
         * group, but emit no capture instructions. */
        if (c->no_capture) {
            c->pos += 1; /* '(' */
            rx_frag_t inner = rx_group_alt(c, open_at);
            if (c->error) {
                return f;
            }
            if (rx_peek(c, 0) != ')') {
                rx_fail_at(c, VELO_ERROR_REGEX_SYNTAX, open_at, "missing ')'");
                return f;
            }
            c->pos += 1; /* ')' */
            return inner;
        }

        if (c->next_group >= VELO_CONFIG_REGEX_MAX_GROUPS) {
            rx_fail(c, VELO_ERROR_REGEX_TOO_MANY_GROUPS,
                    "too many capturing groups");
            return f;
        }
        int g = c->next_group++;
        int32_t gs = rx_emit(c, VELO_RE_GROUP_START);
        if (gs < 0) {
            return f;
        }
        c->code[gs].ch = g;
        c->pos += 1; /* '(' */
        rx_frag_t inner = rx_group_alt(c, open_at);
        if (c->error) {
            return f;
        }
        if (rx_peek(c, 0) != ')') {
            rx_fail_at(c, VELO_ERROR_REGEX_SYNTAX, open_at, "missing ')'");
            return f;
        }
        c->pos += 1; /* ')' */
        int32_t ge = rx_emit(c, VELO_RE_GROUP_END);
        if (ge < 0) {
            return f;
        }
        c->code[ge].ch = g;
        c->code[gs].x = inner.start;
        rx_hole_patch(c, inner.out, ge);
        f.start = gs;
        f.out = rx_hole(c, ge, RX_HOLE_X);
        return f;
    }

    if (ch0 == '[') {
        return rx_class(c);
    }

    if (ch0 == '.' || ch0 == '^' || ch0 == '$') {
        velo_regex_op_t op = (ch0 == '^')   ? VELO_RE_BOL
                             : (ch0 == '$') ? VELO_RE_EOL
                                            : VELO_RE_ANY;
        c->pos += 1;
        int32_t i = rx_emit(c, op);
        if (i < 0) {
            return f;
        }
        f.start = i;
        f.out = rx_hole(c, i, RX_HOLE_X);
        return f;
    }

    if (ch0 == '\\') {
        if (c->pos + 1 >= c->len) {
            rx_fail(c, VELO_ERROR_REGEX_SYNTAX, "trailing backslash");
            return f;
        }
        int esc = rx_peek(c, 1);
        /* \b and \B are zero-width word-boundary assertions. */
        if (esc == 'b' || esc == 'B') {
            c->pos += 2;
            int32_t i = rx_emit(c, esc == 'b' ? VELO_RE_WORD_BOUNDARY
                                              : VELO_RE_NOT_WORD_BOUNDARY);
            if (i < 0) {
                return f;
            }
            f.start = i;
            f.out = rx_hole(c, i, RX_HOLE_X);
            return f;
        }
        /* \xNN — a literal byte given by two hex digits. */
        if (esc == 'x') {
            int h1 = rx_hexval(rx_peek(c, 2));
            int h2 = rx_hexval(rx_peek(c, 3));
            if (h1 < 0 || h2 < 0) {
                rx_fail(c, VELO_ERROR_REGEX_SYNTAX, "\\x needs two hex digits");
                return f;
            }
            c->pos += 4;
            int32_t i = rx_emit(c, VELO_RE_CHAR);
            if (i < 0) {
                return f;
            }
            c->code[i].ch = h1 * 16 + h2;
            f.start = i;
            f.out = rx_hole(c, i, RX_HOLE_X);
            return f;
        }
        if (rx_escape_unsupported(esc)) {
            rx_fail(c, VELO_ERROR_REGEX_SYNTAX, "unsupported escape");
            return f;
        }
        int32_t lit = 0;
        velo_regex_op_t op = rx_escape_op(esc, &lit);
        c->pos += 2;
        int32_t i = rx_emit(c, op);
        if (i < 0) {
            return f;
        }
        if (op == VELO_RE_CHAR) {
            c->code[i].ch = lit;
        }
        f.start = i;
        f.out = rx_hole(c, i, RX_HOLE_X);
        return f;
    }

    /* Literal byte. */
    c->pos += 1;
    int32_t i = rx_emit(c, VELO_RE_CHAR);
    if (i < 0) {
        return f;
    }
    c->code[i].ch = ch0;
    f.start = i;
    f.out = rx_hole(c, i, RX_HOLE_X);
    return f;
}

/**
 * @brief Parses a brace bound @c {n}, @c {n,}, @c {n,m}, @c {,m} or @c {,}
 *        (a missing min is 0, as in Python's `re`) starting at the current
 *        '{'. On success advances past '}' and reports the bounds; on a
 *        malformed bound leaves the cursor untouched so '{' is taken literally.
 *        A well-formed bound whose max is below its min records an error.
 */
static bool
rx_parse_bound(rx_compiler_t *c, int *out_n, int *out_m, bool *out_inf)
{
    size_t p = c->pos + 1; /* skip '{' */
    if (p >= c->len ||
        (!isdigit((unsigned char)c->src[p]) && c->src[p] != ',')) {
        return false;
    }
    int n = 0;
    while (p < c->len && isdigit((unsigned char)c->src[p])) {
        n = n * 10 + (c->src[p] - '0');
        if (n > 100000) {
            return false;
        }
        p++;
    }
    int m = n;
    bool inf = false;
    if (p < c->len && c->src[p] == ',') {
        p++;
        if (p < c->len && c->src[p] == '}') {
            inf = true;
        } else {
            if (p >= c->len || !isdigit((unsigned char)c->src[p])) {
                return false;
            }
            m = 0;
            while (p < c->len && isdigit((unsigned char)c->src[p])) {
                m = m * 10 + (c->src[p] - '0');
                if (m > 100000) {
                    return false;
                }
                p++;
            }
        }
    }
    if (p >= c->len || c->src[p] != '}') {
        return false;
    }
    p++; /* skip '}' */
    if (!inf && m < n) {
        rx_fail_at(c, VELO_ERROR_REGEX_SYNTAX, c->pos + 1,
                   "min repeat greater than max repeat");
        return false;
    }
    *out_n = n;
    *out_m = m;
    *out_inf = inf;
    c->pos = p;
    return true;
}

/** @brief Re-parses the atom at @p atom_pos (to replicate {n,m}), charging
 *  the bytes it reads again to the compile's work. */
static rx_frag_t
rx_reparse_atom(rx_compiler_t *c, size_t atom_pos)
{
    c->work += (int64_t)(c->atom_end - atom_pos);
    c->pos = atom_pos;
    return rx_atom(c);
}

/**
 * @brief Lowers @c atom{n,m} by replicating the operand: @p n mandatory copies
 *        followed by either a star (open upper bound) or optional copies.
 *
 * Every replica CAPTURES, and with the SAME group ids: each
 * re-parse restarts group numbering at @p first_group, so `(ab){2,3}` emits
 * three copies of group 1 and, with per-thread captures, reports the last
 * iteration taken — exactly like `(ab)+`. The caller restores the group
 * counter past the operand's groups afterwards, so a `{0}` (no replica at
 * all) still reserves its groups and later groups keep their numbers.
 * @p first is the copy the caller already parsed, the first replica (unless
 * the bound is `{0}`), so a `{1}` or `{0,1}` re-reads nothing.
 */
static rx_frag_t
rx_repeat(rx_compiler_t *c, size_t atom_pos, int first_group, int n, int m,
          bool inf, bool lazy, rx_frag_t first)
{
    rx_frag_t acc = {0, -1};
    bool have = false;
    bool kept = n > 0 || m > 0 || inf; /* else the caller discarded it */

    for (int i = 0; i < n + (inf ? 1 : m - n); i++) {
        rx_frag_t copy = first;
        if (!kept) {
            c->next_group = first_group;
            copy = rx_reparse_atom(c, atom_pos);
            if (c->error) {
                return copy;
            }
        }
        kept = false;
        if (i >= n) {
            copy = inf ? rx_wrap_star(c, copy, lazy)
                       : rx_wrap_question(c, copy, lazy);
        }
        acc = have ? rx_concat(c, acc, copy) : copy;
        have = true;
    }

    if (!have) {
        return rx_epsilon(c); /* {0} — matches the empty string */
    }
    return acc;
}

/**
 * @brief True when a quantifier starts at the scan position: @c *, @c +,
 *        @c ?, or a well-formed brace bound. The cursor is left where it was;
 *        a bound whose max is below its min records rx_parse_bound's error.
 */
static bool
rx_at_quantifier(rx_compiler_t *c)
{
    int ch = rx_peek(c, 0);
    if (ch == '*' || ch == '+' || ch == '?') {
        return true;
    }
    if (ch != '{') {
        return false;
    }
    size_t saved = c->pos;
    int n;
    int m;
    bool inf;
    bool bound = rx_parse_bound(c, &n, &m, &inf);
    c->pos = saved;
    return bound;
}

/** @brief True when the atom at the scan position is a zero-width assertion
 *         (@c ^, @c $, @c \b, @c \B) or the @c (?i) flag: nothing a
 *         quantifier could repeat. A new zero-width atom in rx_atom belongs
 *         here too. */
static bool
rx_at_zero_width(const rx_compiler_t *c)
{
    int ch = rx_peek(c, 0);
    if (ch == '^' || ch == '$') {
        return true;
    }
    if (ch == '\\') {
        return rx_peek(c, 1) == 'b' || rx_peek(c, 1) == 'B';
    }
    return ch == '(' && rx_peek(c, 1) == '?' && rx_peek(c, 2) == 'i' &&
           rx_peek(c, 3) == ')';
}

/**
 * @brief Refuses a quantifier right after a complete one (@c a**, @c a{2}*,
 *        @c a*??). A @c + there is Python's possessive form, which this
 *        engine does not have.
 */
static void
rx_refuse_second_quantifier(rx_compiler_t *c)
{
    if (c->error || !rx_at_quantifier(c)) {
        return;
    }
    rx_fail(c, VELO_ERROR_REGEX_SYNTAX,
            rx_peek(c, 0) == '+' ? "possessive quantifier is not supported"
                                 : "multiple repeat");
}

/**
 * @brief Parses an atom plus an optional postfix quantifier (* + ? {n,m}),
 *        each optionally lazy (a trailing ?).
 */
static rx_frag_t
rx_quant(rx_compiler_t *c)
{
    size_t atom_pos = c->pos;
    int32_t saved_code = c->code_len;
    int saved_holes = c->holes_len;
    int saved_group = c->next_group;

    /* A quantifier where an atom starts (`*a`, `a|+`, `({2})`) or after an
     * assertion (`^*`, `\b+`, `(?i)?`) has nothing to repeat. */
    bool quant = rx_at_quantifier(c);
    if (c->error) {
        return (rx_frag_t){0, -1}; /* a bound's min > max, recorded */
    }
    if (quant) {
        rx_fail(c, VELO_ERROR_REGEX_SYNTAX, "nothing to repeat");
        return (rx_frag_t){0, -1};
    }
    bool assertion = rx_at_zero_width(c);
    rx_frag_t a = rx_atom(c);
    if (c->error) {
        return a;
    }
    if (assertion && rx_at_quantifier(c)) {
        rx_fail(c, VELO_ERROR_REGEX_SYNTAX, "nothing to repeat");
        return a;
    }

    int op = rx_peek(c, 0);
    if (op == '*' || op == '+' || op == '?') {
        c->pos += 1;
        bool lazy = (rx_peek(c, 0) == '?'); /* trailing ? makes it lazy */
        if (lazy) {
            c->pos += 1;
        }
        rx_frag_t r = (op == '*')   ? rx_wrap_star(c, a, lazy)
                      : (op == '+') ? rx_wrap_plus(c, a, lazy)
                                    : rx_wrap_question(c, a, lazy);
        rx_refuse_second_quantifier(c);
        return r;
    }
    if (op == '{') {
        int n;
        int m;
        bool inf;
        size_t brace = c->pos;
        if (rx_parse_bound(c, &n, &m, &inf)) {
            /* Refuse BEFORE expanding: each replica costs what the one copy
             * just parsed did (an optional one or a star a split more), and
             * nested bounds multiply, so expanding first could allocate
             * without limit. */
            int64_t one = (int64_t)c->code_len - saved_code;
            one = one > 0 ? one : 1;
            int64_t need = (int64_t)saved_code + (int64_t)n * one +
                           (inf ? one + 1 : ((int64_t)m - n) * (one + 1));
            if (need > c->max_program) {
                rx_fail_at(c, VELO_ERROR_REGEX_PROGRAM_FULL, brace,
                           "pattern too large");
                return a;
            }
            bool lazy = (rx_peek(c, 0) == '?');
            if (lazy) {
                c->pos += 1;
            }
            size_t after = c->pos; /* position just past '}' (and a '?') */
            /* The copy parsed is the first replica; only a `{0}` discards
             * it. Every replica reuses the operand's
             * group ids, and the counter ends past them whether or not any
             * replica was emitted. */
            int after_group = c->next_group;
            size_t outer_end = c->atom_end;
            c->atom_end = brace;
            if (n == 0 && m == 0 && !inf) {
                c->code_len = saved_code;
                c->holes_len = saved_holes;
            }
            c->next_group = saved_group;
            rx_frag_t r =
                rx_repeat(c, atom_pos, saved_group, n, m, inf, lazy, a);
            c->atom_end = outer_end;
            c->next_group = after_group;
            c->pos = after;
            rx_refuse_second_quantifier(c);
            return r;
        }
        /* Not a valid bound: fall through, '{' becomes a literal atom. */
    }
    return a;
}

/** @brief True at a boundary that ends a concatenation. */
static bool
rx_at_cat_end(const rx_compiler_t *c)
{
    return c->pos >= c->len || rx_peek(c, 0) == '|' || rx_peek(c, 0) == ')';
}

/** @brief Parses a concatenation of quantified atoms. */
static rx_frag_t
rx_cat(rx_compiler_t *c)
{
    if (rx_at_cat_end(c)) {
        return rx_epsilon(c);
    }

    rx_frag_t a = rx_quant(c);
    if (c->error) {
        return a;
    }

    while (!rx_at_cat_end(c)) {
        rx_frag_t b = rx_quant(c);
        if (c->error) {
            return a;
        }
        a = rx_concat(c, a, b);
    }
    return a;
}

/** @brief Parses a left-associative alternation (a|b|c|…). */
static rx_frag_t
rx_alt(rx_compiler_t *c)
{
    rx_frag_t a = rx_cat(c);
    if (c->error) {
        return a;
    }

    while (rx_peek(c, 0) == '|') {
        c->pos += 1; /* '|' */
        rx_frag_t b = rx_cat(c);
        if (c->error) {
            return a;
        }
        int32_t s = rx_emit(c, VELO_RE_SPLIT);
        if (s < 0) {
            return a;
        }
        c->code[s].x = a.start;
        c->code[s].y = b.start;
        a.start = s;
        a.out = rx_hole_join(c, a.out, b.out);
    }
    return a;
}

/** @brief The program cap a compile with @p max_program applies: the
 *         configured default for 0 or less, never past RX_MAX_PROGRAM_LIMIT. */
static int32_t
rx_max_program(int64_t max_program)
{
    if (max_program <= 0) {
        return VELO_CONFIG_REGEX_MAX_PROGRAM;
    }
    return max_program > RX_MAX_PROGRAM_LIMIT ? RX_MAX_PROGRAM_LIMIT
                                              : (int32_t)max_program;
}

/** @brief Allocates and zeroes a compiler with empty code and hole buffers. */
static velo_error_code_t
rx_compiler_alloc(rx_compiler_t *c)
{
    *c = (rx_compiler_t){0};
    /* VELO_CONFIG_REGEX_MAX_INSTR is the initial size, not a cap: rx_emit grows
     * the buffer (and rx_hole the pool) on demand, so pattern complexity is
     * bounded by memory, not the constant. */
    c->code_cap = VELO_CONFIG_REGEX_MAX_INSTR;
    c->code = calloc((size_t)c->code_cap, sizeof(velo_regex_instr_t));
    c->holes_cap = 2 * VELO_CONFIG_REGEX_MAX_INSTR + 8;
    c->holes = calloc((size_t)c->holes_cap, sizeof(rx_hole_t));
    if (!c->code || !c->holes) {
        free(c->code);
        free(c->holes);
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    c->next_group = 1;          /* group 0 is the implicit whole-match group */
    c->max_program = INT32_MAX; /* the scanner's automaton is not capped */
    return VELO_SUCCESS;
}

/** @brief Shrinks the bytecode buffer and packages it into a program. */
static velo_error_code_t
rx_compiler_finish(rx_compiler_t *c, velo_regex_t **out_program)
{
    velo_regex_t *prog = malloc(sizeof(velo_regex_t));
    if (!prog) {
        free(c->code);
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    velo_regex_instr_t *exact =
        realloc(c->code, (size_t)c->code_len * sizeof(velo_regex_instr_t));
    prog->code = exact ? exact : c->code;
    prog->size = (size_t)c->code_len;
    prog->icase = c->icase;
    prog->ngroups =
        c->next_group; /* next id to assign == count incl. group 0 */
    *out_program = prog;
    return VELO_SUCCESS;
}

/* velo_regex_compile, and when it fails, where and why in @p out_error. */
static velo_error_code_t
rx_compile(const char *pattern, size_t length, int token_type,
           int64_t max_program, velo_regex_t **out_program,
           velo_regex_syntax_error_t *out_error)
{
    *out_program = NULL;
    *out_error = (velo_regex_syntax_error_t){0, "out of memory"};
    rx_compiler_t c;
    velo_error_code_t e = rx_compiler_alloc(&c);
    if (e != VELO_SUCCESS) {
        return e;
    }
    c.max_program = rx_max_program(max_program);
    c.src = pattern;
    c.len = length;
    c.token_type = token_type;

    /* Implicit whole-match group 0 wraps the entire pattern. */
    int32_t gs0 = rx_emit(&c, VELO_RE_GROUP_START);
    if (gs0 >= 0) {
        c.code[gs0].ch = 0;
    }

    rx_frag_t top = rx_alt(&c);

    if (!c.error && c.pos != c.len) {
        /* rx_alt stops only at the end or at a ')' it did not open. */
        rx_fail(&c, VELO_ERROR_REGEX_SYNTAX, "unbalanced ')'");
    }

    if (!c.error && gs0 >= 0) {
        c.code[gs0].x = top.start;
        int32_t ge0 = rx_emit(&c, VELO_RE_GROUP_END);
        int32_t m = rx_emit(&c, VELO_RE_MATCH);
        if (!c.error && ge0 >= 0 && m >= 0) {
            c.code[ge0].ch = 0;
            c.code[ge0].x = m;
            c.code[m].ch = token_type;
            rx_hole_patch(&c, top.out, ge0);
        }
    }

    free(c.holes);

    if (c.error) {
        free(c.code);
        out_error->offset = c.error_pos;
        out_error->rule = c.error_rule != NULL ? c.error_rule : "out of memory";
        return c.error;
    }
    return rx_compiler_finish(&c, out_program);
}

velo_error_code_t
velo_regex_compile_limited(const char *pattern, size_t length, int token_type,
                           int64_t max_program, velo_regex_t **out_program)
{
    if (out_program) {
        *out_program = NULL;
    }
    if (!pattern || !out_program) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    velo_regex_syntax_error_t ignored;
    return rx_compile(pattern, length, token_type, max_program, out_program,
                      &ignored);
}

velo_error_code_t
velo_regex_compile(const char *pattern, size_t length, int token_type,
                   velo_regex_t **out_program)
{
    return velo_regex_compile_limited(pattern, length, token_type, 0,
                                      out_program);
}

velo_error_code_t
velo_regex_check_limited(const char *pattern, size_t length,
                         int64_t max_program,
                         velo_regex_syntax_error_t *out_error)
{
    if (!pattern || !out_error) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    velo_regex_t *prog = NULL;
    velo_error_code_t e =
        rx_compile(pattern, length, 0, max_program, &prog, out_error);
    velo_regex_destroy(prog);
    return e;
}

velo_error_code_t
velo_regex_check(const char *pattern, size_t length,
                 velo_regex_syntax_error_t *out_error)
{
    return velo_regex_check_limited(pattern, length, 0, out_error);
}

void
velo_regex_destroy(velo_regex_t *program)
{
    if (!program) {
        return;
    }
    free(program->code);
    free(program);
}

void
velo_regex_print(const velo_regex_t *program)
{
    if (!program) {
        return;
    }
    for (size_t i = 0; i < program->size; i++) {
        const velo_regex_instr_t *in = &program->code[i];
        velo_text_printf(stdout, "%8zu: %-12s ", i, rx_op_names[in->opcode]);
        switch ((velo_regex_op_t)in->opcode) {
        case VELO_RE_CHAR:
            velo_text_printf(stdout, "'%c' -> %d", (char)in->ch, in->x);
            break;
        case VELO_RE_RANGE:
            velo_text_printf(stdout, "'%c'-'%c'", (char)in->ch, (char)in->ch2);
            break;
        case VELO_RE_MATCH:
            velo_text_printf(stdout, "token=%d prio=%d", in->ch, in->x);
            break;
        case VELO_RE_GROUP_START:
        case VELO_RE_GROUP_END:
            velo_text_printf(stdout, "#%d -> %d", in->ch, in->x);
            break;
        case VELO_RE_CLASS_BEGIN_INCLUSIVE:
        case VELO_RE_CLASS_BEGIN_EXCLUSIVE:
            velo_text_printf(stdout, "exit=%d", in->x);
            break;
        case VELO_RE_JUMP:
            velo_text_printf(stdout, "-> %d", in->x);
            break;
        case VELO_RE_SPLIT:
            velo_text_printf(stdout, "-> %d, %d", in->x, in->y);
            break;
        case VELO_RE_ANY:
        case VELO_RE_DIGIT:
        case VELO_RE_NON_DIGIT:
        case VELO_RE_WORD:
        case VELO_RE_NON_WORD:
        case VELO_RE_SPACE:
        case VELO_RE_NON_SPACE:
        case VELO_RE_BOL:
        case VELO_RE_EOL:
        case VELO_RE_WORD_BOUNDARY:
        case VELO_RE_NOT_WORD_BOUNDARY:
            velo_text_printf(stdout, "-> %d", in->x);
            break;
        case VELO_RE_CLASS_END:
            break;
        }
        velo_text_printf(stdout, "\n");
    }
}

/* ========================================================================== */
/* Pike VM core (shared by all front ends)                                    */
/* ========================================================================== */

/** Per-thread matching states (normal text vs. inside a character class). */
enum {
    RX_NORMAL,
    RX_INCLUSIVE,
    RX_EXCLUSIVE,
};

/** @brief Appends a thread to a work list; false on capacity overflow. */
static bool
rx_add(velo_regex_thread_t *list, size_t *len, size_t capacity, int32_t pc,
       int32_t state, int32_t class_end)
{
    if (*len >= capacity) {
        return false;
    }
    list[*len].pc = pc;
    list[*len].state = state;
    list[*len].class_end = class_end;
    (*len)++;
    return true;
}

/** Forces a hot helper inline so each of rx_vm_step's two traversals gets its
 *  own copy with the constant @c dfs argument folded away (MEASURED: left to
 *  the compiler, the capture-free traversal ran ~2x slower than before the
 *  depth-first one existed). */
#if defined(__GNUC__) || defined(__clang__)
#define RX_FORCE_INLINE inline __attribute__((always_inline))
#elif defined(_MSC_VER)
#define RX_FORCE_INLINE __forceinline
#else
#define RX_FORCE_INLINE inline
#endif

/** A per-thread capture slot nobody has written yet (group did not take part).
 */
#define RX_CAP_UNSET SIZE_MAX

/**
 * One entry of the epsilon-closure stack (@ref rx_vm_step).
 *
 * Two kinds share the struct: a VISIT frame (@c slot < 0) is a thread to
 * expand at @c pc; a RESTORE frame (@c slot >= 0) puts @c old back into the
 * working capture row's slot @c slot once the subtree that overwrote it has
 * been fully explored — the explicit-stack form of the recursive Pike VM's
 * "save, recurse, restore" around a capture instruction. (A 16-byte union
 * layout was MEASURED slower than these 24 bytes and dropped.)
 */
typedef struct {
    int32_t pc;        /**< VISIT: instruction to expand.            */
    int32_t state;     /**< VISIT: matching state (normal / class).  */
    int32_t class_end; /**< VISIT: resume index once a class matches. */
    int32_t slot;      /**< RESTORE: capture slot; -1 for a VISIT.   */
    size_t old;        /**< RESTORE: the value to put back.          */
} rx_frame_t;

/**
 * Epsilon-closure stack capacity a program of @p n instructions needs — ONE
 * copy, read by rx_stack_need and by both stack-buffer declarations.
 *
 * Each pc is EXPANDED at most once per step (visit-time dedup), the seed
 * itself is expanded without being pushed, and one expansion pushes at most
 * two frames (a SPLIT's two successors, or a capture's RESTORE plus its
 * successor), so a single seed's closure never holds more than 2 * n frames
 * at once; the + 1 is margin.
 */
#define RX_STACK_NEED(n) (1 + 2 * (n))

/** @brief RX_STACK_NEED for a run-time program size. */
static size_t
rx_stack_need(size_t prog_size)
{
    return RX_STACK_NEED(prog_size);
}

/**
 * @brief Capture-row width (slots per thread) for a program of @p ngroups
 *        groups, or 0 when per-thread captures would buy nothing.
 *
 * THE ONE COPY of "does this program take the per-thread capture path", read
 * by rx_run_buffer, velo_regex_matcher_run and the public
 * velo_regex_capture_row_slots (which a streaming caller sizes its rows by).
 * Only group 0 (@p ngroups <= 1) needs none: its span is the match itself,
 * which the shared write already records exactly.
 */
static size_t
rx_row_slots(int ngroups)
{
    if (ngroups <= 1) {
        return 0;
    }
    size_t g = (size_t)ngroups;
    if (g > VELO_CONFIG_REGEX_MAX_GROUPS) {
        g = VELO_CONFIG_REGEX_MAX_GROUPS;
    }
    return 2 * g;
}

/** Mutable VM state for one position step. */
typedef struct {
    const velo_regex_instr_t *code;
    velo_regex_thread_t *clist;
    velo_regex_thread_t *nlist;
    size_t cap;
    size_t clen;
    size_t nlen;
    velo_regex_capture_t *submatch; /**< Optional capture array (or NULL). */

    /* PER-THREAD CAPTURES. When @c stride > 0 every thread owns a
     * capture row of @c stride slots (start/end per group, RX_CAP_UNSET when
     * unwritten), held in arrays PARALLEL to the work lists: @c ccaps row i
     * belongs to @c clist[i], @c ncaps row i to @c nlist[i]. The row of the
     * thread being expanded is @c cur (its seed's row, written in place and
     * put back by RESTORE frames); a consuming transition copies it into the
     * next list's row, and an accept that beats the best so far copies it
     * into @c best. When @c stride == 0 no per-thread capture work is done at
     * all — @c submatch, if set, gets the legacy shared last-writer-wins
     * writes (exact for group 0, which is all a stride-0 caller relies on). */
    size_t stride; /**< Capture slots per thread (2 * ngroups), or 0. */
    size_t *ccaps; /**< Capture rows parallel to @c clist (stride > 0). */
    size_t *ncaps; /**< Capture rows parallel to @c nlist (stride > 0). */
    size_t *cur;   /**< Row of the thread being expanded: its seed's own
                        @c ccaps row, dead to the list once expanded. */
    /** Row of the best accept so far; turned into @c submatch only by
     *  rx_capture_publish (at the end of a run, or at a streaming save), not
     *  at every accept — MEASURED ~4 ns/byte on a pattern that accepts at
     *  every byte. */
    size_t best[2 * VELO_CONFIG_REGEX_MAX_GROUPS];

    rx_frame_t *stack; /**< Epsilon-closure stack (see rx_stack_need). */
    size_t stack_cap;  /**< Frames available in @c stack.              */

    /* Per-instruction dedup: a pc is EXPANDED at most once per step (and
     * added to the next list at most once), which breaks epsilon cycles and
     * keeps the live thread count <= program size, giving linear-time
     * matching. Stamped with @c gen each step. */
    int32_t *cseen; /**< Generation a pc was last expanded in, per pc. */
    int32_t *nseen; /**< Generation last seen on the next list, per pc. */
    int32_t gen;    /**< Current step generation (increments each step). */

    bool icase;    /**< Fold ASCII case in literal/range comparisons. */
    int prev_byte; /**< Byte consumed to reach this position (-1 at start). */

    bool have_match;  /**< Whether any accept has been recorded. */
    size_t match_end; /**< End offset of the best (longest) accept. */
    int match_token;  /**< Token of the best accept. */
    int match_prio;   /**< Priority (rule index) of the best accept. */
    size_t work; /**< Threads rx_expand has expanded: the budget's charge. */
} rx_vm_t;

/** @brief Folds an ASCII byte to lower case for case-insensitive matching. */
static int32_t
rx_fold(int32_t ch)
{
    return (ch >= 'A' && ch <= 'Z') ? ch + ('a' - 'A') : ch;
}

/** @brief True if @p c is a word byte (alphanumeric or underscore). */
static bool
rx_is_word(int c)
{
    return c >= 0 && (isalnum((unsigned char)c) || c == '_');
}

/** @brief Pushes a VISIT frame onto the closure stack; false on overflow. */
static bool
rx_push(rx_vm_t *vm, size_t *sp, int32_t pc, int32_t state, int32_t class_end)
{
    if (*sp >= vm->stack_cap) {
        return false;
    }
    rx_frame_t *f = &vm->stack[(*sp)++];
    f->pc = pc;
    f->state = state;
    f->class_end = class_end;
    f->slot = -1;
    return true;
}

/** @brief Adds a thread to the current list, skipping per-step duplicate pcs
 *         (the breadth-first step's epsilon add; see rx_vm_step). */
static bool
rx_add_c(rx_vm_t *vm, int32_t pc, int32_t state, int32_t class_end)
{
    if (vm->cseen[pc] == vm->gen) {
        return true; /* already queued this step */
    }
    vm->cseen[pc] = vm->gen;
    return rx_add(vm->clist, &vm->clen, vm->cap, pc, state, class_end);
}

/**
 * @brief Follows an epsilon edge: onto the closure stack in the depth-first
 *        (per-thread capture) step, or onto the current list in the
 *        breadth-first one. @p dfs is a constant at each rx_expand call site,
 *        so each inlined copy keeps only its own arm.
 */
static RX_FORCE_INLINE bool
rx_eps(rx_vm_t *vm, size_t *sp, bool dfs, int32_t pc, int32_t state,
       int32_t class_end)
{
    return dfs ? rx_push(vm, sp, pc, state, class_end)
               : rx_add_c(vm, pc, state, class_end);
}

/**
 * @brief Records a capture write at a GROUP_START/END for group @p g.
 *
 * Per-thread mode pushes a RESTORE frame for the slot's old value (BEFORE the
 * successor is pushed, so it pops after that whole subtree) and writes the
 * working row (@c cur); shared mode writes @c submatch directly (the legacy
 * last-writer-wins behaviour, kept for the stride-0 callers).
 */
static RX_FORCE_INLINE bool
rx_capture(rx_vm_t *vm, size_t *sp, bool dfs, int32_t g, bool is_end,
           size_t input_pos)
{
    if (g < 0 || g >= VELO_CONFIG_REGEX_MAX_GROUPS) {
        return true;
    }
    if (dfs) {
        size_t slot = 2 * (size_t)g + (is_end ? 1 : 0);
        if (slot >= vm->stride) {
            return true;
        }
        if (*sp >= vm->stack_cap) {
            return false;
        }
        rx_frame_t *f = &vm->stack[(*sp)++];
        f->slot = (int32_t)slot;
        f->old = vm->cur[slot];
        vm->cur[slot] = input_pos;
    } else if (vm->submatch) {
        if (is_end) {
            vm->submatch[g].end = input_pos;
            vm->submatch[g].valid = true;
        } else {
            vm->submatch[g].start = input_pos;
        }
    }
    return true;
}

/** @brief Adds a thread to the next list, skipping per-step duplicate pcs.
 *         In the depth-first (per-thread capture) step it inherits the
 *         working capture row; @p dfs is constant per inlined call site. */
static RX_FORCE_INLINE bool
rx_add_n(rx_vm_t *vm, bool dfs, int32_t pc, int32_t state, int32_t class_end)
{
    if (vm->nseen[pc] == vm->gen) {
        return true; /* a higher-priority thread got here first */
    }
    vm->nseen[pc] = vm->gen;
    if (!rx_add(vm->nlist, &vm->nlen, vm->cap, pc, state, class_end)) {
        return false;
    }
    if (dfs) {
        memcpy(vm->ncaps + (vm->nlen - 1) * vm->stride, vm->cur,
               vm->stride * sizeof(size_t));
    }
    return true;
}

/** @brief Writes the best accept's capture row into @c submatch. Only for a
 *         per-thread capture run that has recorded an accept. */
static void
rx_capture_publish(const rx_vm_t *vm)
{
    size_t ngroups = vm->stride / 2;
    for (size_t g = 0; g < ngroups; g++) {
        size_t s = vm->best[2 * g];
        size_t e = vm->best[2 * g + 1];
        bool valid = s != RX_CAP_UNSET && e != RX_CAP_UNSET;
        vm->submatch[g].start = valid ? s : 0;
        vm->submatch[g].end = valid ? e : 0;
        vm->submatch[g].valid = valid;
    }
}

/** @brief Inverse of rx_capture_publish: rebuilds the best row from
 *         @c submatch, for a streaming run resuming after a yield. Lossless,
 *         because an accepting thread has no half-open group. */
static void
rx_capture_load(rx_vm_t *vm)
{
    size_t ngroups = vm->stride / 2;
    for (size_t g = 0; g < ngroups; g++) {
        bool valid = vm->submatch[g].valid;
        vm->best[2 * g] = valid ? vm->submatch[g].start : RX_CAP_UNSET;
        vm->best[2 * g + 1] = valid ? vm->submatch[g].end : RX_CAP_UNSET;
    }
}

/**
 * @brief Expands one thread @p th at @p input_pos for input byte @p uc:
 *        consuming transitions go onto the next list, epsilon transitions
 *        (split, jump, group markers, anchors, class scanning) through rx_eps.
 *        Returns false on a list or stack overflow.
 */
static RX_FORCE_INLINE bool
rx_expand(rx_vm_t *vm, size_t *sp, bool dfs, velo_regex_thread_t th, int32_t fc,
          unsigned char uc, size_t input_pos, bool at_end)
{
    const velo_regex_instr_t *pc = &vm->code[th.pc];
    vm->work++;
    int32_t lit = vm->icase ? rx_fold(pc->ch) : pc->ch;
    int32_t lo = lit;
    int32_t hi = vm->icase ? rx_fold(pc->ch2) : pc->ch2;

    switch ((velo_regex_op_t)pc->opcode) {
    case VELO_RE_CHAR:
        switch (th.state) {
        case RX_NORMAL:
            if (fc == lit &&
                !rx_add_n(vm, dfs, pc->x, RX_NORMAL, th.class_end)) {
                return false;
            }
            break;
        case RX_INCLUSIVE:
            if (fc == lit) {
                if (!rx_add_n(vm, dfs, th.class_end, RX_NORMAL, th.class_end)) {
                    return false;
                }
            } else if (!rx_eps(vm, sp, dfs, th.pc + 1, RX_INCLUSIVE,
                               th.class_end)) {
                return false;
            }
            break;
        case RX_EXCLUSIVE:
            /* Matching an excluded member kills the thread; otherwise keep
             * checking the REMAINING members — a negated class accepts the
             * byte only if it matches NONE, so success is decided at
             * CLASS_END, not on the first mismatch. */
            if (fc != lit &&
                !rx_eps(vm, sp, dfs, th.pc + 1, RX_EXCLUSIVE, th.class_end)) {
                return false;
            }
            break;
        default:
            break;
        }
        break;

    case VELO_RE_RANGE:
        switch (th.state) {
        case RX_NORMAL:
            break; /* a bare range is only meaningful inside a class */
        case RX_INCLUSIVE:
            if (fc >= lo && fc <= hi) {
                if (!rx_add_n(vm, dfs, th.class_end, RX_NORMAL, th.class_end)) {
                    return false;
                }
            } else if (!rx_eps(vm, sp, dfs, th.pc + 1, RX_INCLUSIVE,
                               th.class_end)) {
                return false;
            }
            break;
        case RX_EXCLUSIVE:
            /* See the CHAR case: a mismatch advances to the next member;
             * only CLASS_END accepts. */
            if (!(fc >= lo && fc <= hi) &&
                !rx_eps(vm, sp, dfs, th.pc + 1, RX_EXCLUSIVE, th.class_end)) {
                return false;
            }
            break;
        default:
            break;
        }
        break;

    case VELO_RE_ANY:
    case VELO_RE_DIGIT:
    case VELO_RE_NON_DIGIT:
    case VELO_RE_WORD:
    case VELO_RE_NON_WORD:
    case VELO_RE_SPACE:
    case VELO_RE_NON_SPACE: {
        bool hit = rx_class_matches((velo_regex_op_t)pc->opcode, uc);
        switch (th.state) {
        case RX_NORMAL:
            if (hit && !rx_add_n(vm, dfs, pc->x, RX_NORMAL, th.class_end)) {
                return false;
            }
            break;
        case RX_INCLUSIVE:
            if (hit) {
                if (!rx_add_n(vm, dfs, th.class_end, RX_NORMAL, th.class_end)) {
                    return false;
                }
            } else if (!rx_eps(vm, sp, dfs, th.pc + 1, RX_INCLUSIVE,
                               th.class_end)) {
                return false;
            }
            break;
        case RX_EXCLUSIVE:
            /* See the CHAR case: a mismatch advances to the next member;
             * only CLASS_END accepts. */
            if (!hit &&
                !rx_eps(vm, sp, dfs, th.pc + 1, RX_EXCLUSIVE, th.class_end)) {
                return false;
            }
            break;
        default:
            break;
        }
        break;
    }

    case VELO_RE_CLASS_BEGIN_INCLUSIVE:
        return rx_eps(vm, sp, dfs, th.pc + 1, RX_INCLUSIVE, pc->x);
    case VELO_RE_CLASS_BEGIN_EXCLUSIVE:
        return rx_eps(vm, sp, dfs, th.pc + 1, RX_EXCLUSIVE, pc->x);
    case VELO_RE_CLASS_END:
        /* An EXCLUSIVE thread reaches here only after EVERY member
         * mismatched, so the byte is accepted by the negated class: consume
         * it and continue past the class. A member that DOES decide (an
         * inclusive match, or an exclusion) jumps straight to class_end or
         * dies, so it never arrives here; an INCLUSIVE thread that falls
         * through (no member matched) simply dies. At end-of-text the
         * consumed thread lands on the discarded next-list, so the sentinel
         * is never accepted. */
        if (th.state == RX_EXCLUSIVE &&
            !rx_add_n(vm, dfs, th.class_end, RX_NORMAL, th.class_end)) {
            return false;
        }
        break;

    case VELO_RE_BOL:
        if (input_pos == 0) {
            return rx_eps(vm, sp, dfs, pc->x, RX_NORMAL, th.class_end);
        }
        break;
    case VELO_RE_EOL:
        if (at_end) {
            return rx_eps(vm, sp, dfs, pc->x, RX_NORMAL, th.class_end);
        }
        break;
    case VELO_RE_WORD_BOUNDARY:
        if (rx_is_word(vm->prev_byte) != rx_is_word(at_end ? -1 : uc)) {
            return rx_eps(vm, sp, dfs, pc->x, RX_NORMAL, th.class_end);
        }
        break;
    case VELO_RE_NOT_WORD_BOUNDARY:
        if (rx_is_word(vm->prev_byte) == rx_is_word(at_end ? -1 : uc)) {
            return rx_eps(vm, sp, dfs, pc->x, RX_NORMAL, th.class_end);
        }
        break;

    case VELO_RE_MATCH: {
        /* Threads are expanded in PRIORITY order (see rx_vm_step), so the
         * first accept at a given end is the highest-priority path to it; a
         * later step's accept is longer and wins outright. */
        size_t end = input_pos;
        int prio = pc->x;
        if (!vm->have_match || end > vm->match_end ||
            (end == vm->match_end && prio < vm->match_prio)) {
            vm->have_match = true;
            vm->match_end = end;
            vm->match_token = pc->ch;
            vm->match_prio = prio;
            if (dfs) {
                memcpy(vm->best, vm->cur, vm->stride * sizeof(size_t));
            }
        }
        break;
    }

    case VELO_RE_JUMP:
        return rx_eps(vm, sp, dfs, pc->x, RX_NORMAL, th.class_end);
    case VELO_RE_SPLIT:
        /* Depth-first: y first, so x (the preferred branch) pops — and is
         * expanded, with its whole subtree — before y. Breadth-first: queue
         * order is immaterial to the match (only captures care), x first. */
        if (dfs) {
            return rx_push(vm, sp, pc->y, RX_NORMAL, th.class_end) &&
                   rx_push(vm, sp, pc->x, RX_NORMAL, th.class_end);
        }
        return rx_add_c(vm, pc->x, RX_NORMAL, th.class_end) &&
               rx_add_c(vm, pc->y, RX_NORMAL, th.class_end);

    case VELO_RE_GROUP_START:
    case VELO_RE_GROUP_END:
        /* The capture (and its RESTORE frame) goes BEFORE the successor so
         * the restore pops only after the successor's whole subtree. */
        return rx_capture(vm, sp, dfs, pc->ch, pc->opcode == VELO_RE_GROUP_END,
                          input_pos) &&
               rx_eps(vm, sp, dfs, pc->x, RX_NORMAL, th.class_end);
    }
    return true;
}

/**
 * @brief Advances every current thread by one input byte @p uc at @p input_pos,
 *        building the next work list. Returns false on thread-list overflow.
 *
 * TWO TRAVERSALS of the same transitions (rx_expand), chosen by whether the
 * run keeps per-thread captures:
 *
 * - **Breadth-first** (@c stride == 0 — no captures, or only the shared
 *   legacy set): epsilon successors are appended to the current list itself
 *   and processed later in the same step, with add-time dedup. The original
 *   engine's loop, unchanged, so the capture-free paths pay nothing for the
 *   per-thread machinery.
 * - **Depth-first** (@c stride > 0): each current thread's epsilon closure is
 *   explored on an explicit stack, preferred branch first, with visit-time
 *   dedup — the classic recursive Pike VM's order. That keeps both work lists
 *   in PRIORITY order, which is what makes per-thread captures well-defined:
 *   when two paths reach the same pc at the same position (and so have
 *   identical futures) the higher-priority one keeps the slot, and among the
 *   accepts at the longest end the first one expanded is the highest-priority
 *   path to it.
 *
 * Both find the same leftmost-longest match; the order decides only WHOSE
 * captures are reported. The caller swaps the lists afterwards.
 */
static bool
rx_vm_step(rx_vm_t *vm, unsigned char uc, size_t input_pos, bool at_end)
{
    int32_t fc = vm->icase ? rx_fold((int32_t)uc) : (int32_t)uc;

    vm->nlen = 0;
    vm->gen++;

    if (vm->stride == 0) {
        /* Pre-stamp the threads already on the current list so epsilon
         * additions do not re-enqueue a pc present from the previous step. */
        for (size_t i = 0; i < vm->clen; i++) {
            vm->cseen[vm->clist[i].pc] = vm->gen;
        }
        for (size_t i = 0; i < vm->clen; i++) {
            if (!rx_expand(vm, NULL, false, vm->clist[i], fc, uc, input_pos,
                           at_end)) {
                return false;
            }
        }
        return true;
    }

    for (size_t i = 0; i < vm->clen; i++) {
        velo_regex_thread_t seed = vm->clist[i];
        if (vm->cseen[seed.pc] == vm->gen) {
            continue; /* a higher-priority closure already expanded it */
        }
        vm->cseen[seed.pc] = vm->gen;
        /* The seed's own row is dead once its closure is done, so it serves
         * as the working row directly — no copy in. */
        vm->cur = vm->ccaps + i * vm->stride;
        size_t sp = 0;
        if (!rx_expand(vm, &sp, true, seed, fc, uc, input_pos, at_end)) {
            return false;
        }
        while (sp > 0) {
            rx_frame_t f = vm->stack[--sp];
            if (f.slot >= 0) {
                vm->cur[f.slot] = f.old; /* RESTORE after its subtree */
                continue;
            }
            if (vm->cseen[f.pc] == vm->gen) {
                continue; /* already expanded this step */
            }
            vm->cseen[f.pc] = vm->gen;
            velo_regex_thread_t th = {f.pc, f.state, f.class_end};
            if (!rx_expand(vm, &sp, true, th, fc, uc, input_pos, at_end)) {
                return false;
            }
        }
    }

    return true;
}

/**
 * @brief Swaps the current and next work lists (and, in per-thread capture
 *        mode, their parallel capture rows) after a step.
 */
static void
rx_vm_swap(rx_vm_t *vm)
{
    velo_regex_thread_t *tmp = vm->clist;
    vm->clist = vm->nlist;
    vm->nlist = tmp;
    size_t *tcaps = vm->ccaps;
    vm->ccaps = vm->ncaps;
    vm->ncaps = tcaps;
    vm->clen = vm->nlen;
    vm->nlen = 0;
}

/** Capture-row slots rx_run_buffer keeps on the stack before it allocates:
 *  e.g. a 64-instruction program with 4 groups needs 2*64*8 = 1024. */
#define RX_CAPS_STACK_SLOTS 1024

/* ========================================================================== */
/* Non-streaming buffer match                                                 */
/* ========================================================================== */

/** The work storage of a buffer run over a program of at most @c size
 *  instructions: the two work lists, their dedup stamps, the closure stack
 *  and, for a per-thread capture run, the two capture-row arrays. */
typedef struct {
    velo_regex_thread_t *clist;
    velo_regex_thread_t *nlist;
    int32_t *cseen;
    int32_t *nseen;
    rx_frame_t *frames;
    size_t *caps;      /**< @c caps_slots slots, or NULL. */
    size_t caps_slots; /**< Capture-row slots @c caps holds. */
    size_t size;       /**< Instructions the lists, stamps and stack fit. */
} rx_bufs_t;

/** @brief Heap work storage for programs of up to @p size instructions and
 *         @p caps_slots capture-row slots; false when memory runs out (then
 *         nothing is held). */
static bool
rx_bufs_alloc(rx_bufs_t *b, size_t size, size_t caps_slots)
{
    *b = (rx_bufs_t){0};
    velo_regex_thread_t *lists = malloc(2 * size * sizeof(*lists));
    int32_t *seen = malloc(2 * size * sizeof(*seen));
    rx_frame_t *frames = malloc(rx_stack_need(size) * sizeof(*frames));
    size_t *caps = caps_slots > 0 ? malloc(caps_slots * sizeof(*caps)) : NULL;
    if (lists == NULL || seen == NULL || frames == NULL ||
        (caps_slots > 0 && caps == NULL)) {
        free(lists);
        free(seen);
        free(frames);
        free(caps);
        return false;
    }
    *b = (rx_bufs_t){lists,  lists + size, seen,       seen + size,
                     frames, caps,         caps_slots, size};
    return true;
}

/** @brief Frees what rx_bufs_alloc took (NULL-safe on a zeroed one). */
static void
rx_bufs_free(rx_bufs_t *b)
{
    free(b->clist); /* the base of both lists */
    free(b->cseen); /* the base of both stamp arrays */
    free(b->frames);
    free(b->caps);
    *b = (rx_bufs_t){0};
}

/**
 * One buffer run in progress (rx_run_open, rx_run_advance). Between two input
 * bytes the whole match is this record, so a run may stop after any byte and
 * go on later from the same state: the steps it runs and what it charges the
 * budget are the same however it is cut.
 */
typedef struct {
    rx_vm_t vm;
    const char *text;
    size_t len;
    size_t pos;       /**< The next byte of @c text. */
    size_t input_pos; /**< Its logical position in the whole subject. */
    int64_t *budget;  /**< Thread-steps left, or NULL for no limit. */
    bool first_accept;
    bool done;            /**< The run has ended: @c rc and the outs hold. */
    velo_error_code_t rc; /**< Valid once @c done. */
    bool matched;         /**< Valid once @c done with VELO_SUCCESS. */
    size_t end;           /**< Ditto. */
    int token;            /**< Ditto. */
    int64_t spent;        /**< What the last open or advance charged. */
} rx_run_t;

/** @brief Ends @p run with @p rc. */
static void
rx_run_finish(rx_run_t *run, velo_error_code_t rc)
{
    run->rc = rc;
    run->done = true;
    if (rc != VELO_SUCCESS) {
        return;
    }
    run->matched = run->vm.have_match;
    run->end = run->vm.match_end;
    run->token = run->vm.match_token;
    if (run->vm.stride > 0 && run->vm.have_match) {
        rx_capture_publish(&run->vm);
    }
}

/**
 * @brief Starts a run of a program over an in-memory buffer, anchored at the
 *        start, in the storage @p b (which must fit @p prog_size instructions
 *        and, when captures are asked, 2 * @p prog_size capture rows).
 *        rx_run_buffer documents the parameters; the run ends at once (its
 *        @c done set) when the setup spends the budget.
 */
static void
rx_run_open(rx_run_t *run, const rx_bufs_t *b, const velo_regex_instr_t *code,
            size_t prog_size, bool icase, int ngroups, const char *text,
            size_t len, velo_regex_capture_t *submatch, size_t start_input_pos,
            int seed_prev_byte, int64_t *budget, bool first_accept)
{
    *run = (rx_run_t){0};
    run->text = text;
    run->len = len;
    run->input_pos = start_input_pos;
    run->budget = budget;
    run->first_accept = first_accept;
    run->spent = (int64_t)prog_size;
    if (budget != NULL) {
        *budget -= (int64_t)prog_size;
        if (*budget < 0) {
            rx_run_finish(run, VELO_ERROR_REGEX_STEP_BUDGET);
            return;
        }
    }
    rx_vm_t *vm = &run->vm;
    vm->stride = submatch ? rx_row_slots(ngroups) : 0;
    if (vm->stride > 0) {
        /* Two row arrays, parallel to the two work lists. */
        if (2 * prog_size * vm->stride > b->caps_slots) {
            rx_run_finish(run, VELO_ERROR_OUT_OF_MEMORY);
            return;
        }
        vm->ccaps = b->caps;
        vm->ncaps = b->caps + prog_size * vm->stride;
    }

    /* Gen-stamped dedup: 0 means "never seen" this run (gen starts above 0). */
    memset(b->cseen, 0, prog_size * sizeof(int32_t));
    memset(b->nseen, 0, prog_size * sizeof(int32_t));

    vm->code = code;
    vm->clist = b->clist;
    vm->nlist = b->nlist;
    vm->cap = prog_size;
    vm->cseen = b->cseen;
    vm->nseen = b->nseen;
    vm->stack = b->frames;
    vm->stack_cap = rx_stack_need(prog_size);
    vm->icase = icase;
    vm->prev_byte = seed_prev_byte;
    vm->submatch = submatch;

    if (submatch) {
        for (size_t g = 0; g < VELO_CONFIG_REGEX_MAX_GROUPS; g++) {
            submatch[g].start = 0;
            submatch[g].end = 0;
            submatch[g].valid = false;
        }
    }

    vm->clen = 0;
    if (!rx_add(vm->clist, &vm->clen, vm->cap, 0, RX_NORMAL, -1)) {
        rx_run_finish(run, VELO_ERROR_REGEX_TOO_MANY_THREADS);
        return;
    }
    for (size_t s = 0; s < vm->stride; s++) {
        vm->ccaps[s] = RX_CAP_UNSET; /* the seed thread has captured nothing */
    }
}

/**
 * @brief Runs @p run on until it ends, or until it has charged at least
 *        @p quantum thread-steps (counted as the budget counts them) since
 *        this call began, 0 for no such stop. Returns @c run->done; a stop
 *        falls between two bytes, so the next call goes on where this one
 *        left off. @c run->spent is what this call charged.
 */
static bool
rx_run_advance(rx_run_t *run, int64_t quantum)
{
    run->spent = 0;
    rx_vm_t *vm = &run->vm;
    while (!run->done) {
        if (quantum > 0 && run->spent >= quantum) {
            return false;
        }
        bool at_end = (run->pos >= run->len);
        unsigned char ch = at_end ? 0 : (unsigned char)run->text[run->pos];
        if (run->budget != NULL && *run->budget < 0) {
            rx_run_finish(run, VELO_ERROR_REGEX_STEP_BUDGET);
            break;
        }
        vm->work = 0;
        if (!rx_vm_step(vm, ch, run->input_pos, at_end)) {
            rx_run_finish(run, VELO_ERROR_REGEX_TOO_MANY_THREADS);
            break;
        }
        /* Every thread the step expanded, epsilon closure included. */
        int64_t charge = (int64_t)vm->work + 1;
        run->spent += charge;
        if (run->budget != NULL) {
            *run->budget -= charge;
        }
        if (at_end || (run->first_accept && vm->have_match)) {
            rx_run_finish(run, VELO_SUCCESS); /* the end-of-text sentinel, or
                                                 the first accept */
            break;
        }
        rx_vm_swap(vm);
        vm->prev_byte = (int)ch;
        run->pos++;
        run->input_pos++;
        if (vm->clen == 0) {
            rx_run_finish(run, VELO_SUCCESS); /* no thread can go further */
        }
    }
    return true;
}

/**
 * @brief Runs a program over an in-memory buffer, anchored at the start.
 *
 * Fills @p submatch (if non-NULL). Reports the leftmost-longest accept via the
 * out parameters. Work lists are sized to the program (@p prog_size): the live
 * thread count never exceeds the instruction count (per-instruction dedup).
 * Programs up to VELO_CONFIG_REGEX_MAX_INSTR use stack buffers (the common
 * case, zero allocation); larger ones — which compilation can now produce —
 * allocate. Each call has its own buffers, so it stays reentrant.
 *
 * CAPTURE STORAGE. When @p submatch is requested AND the program
 * has a capturing group beyond the implicit group 0 (@p ngroups > 1), every
 * thread carries its own capture row (see rx_vm_t::stride), so a group inside
 * a quantifier reports its LAST iteration within the winning match exactly.
 * The rows are a PER-CALL pool: two arrays parallel to the work lists,
 * both owned by this call — on the stack when they fit in
 * RX_CAPS_STACK_SLOTS, else one malloc freed before return. This call never
 * yields, so no pointer into the pool outlives it; the scheduler arena is not
 * used because velo_regex_exec is callable outside any scheduler slice. With
 * no submatch, or only group 0 (whose span is the match itself, which the
 * shared write already gets exactly), NO per-thread capture work is done.
 *
 * @p start_input_pos seeds the LOGICAL position of @p text[0] and @p
 * seed_prev_byte the byte notionally before it (-1 for none). A plain match
 * passes 0 / -1. An unanchored search over a suffix passes the suffix as @p
 * text with @p start_input_pos = its offset in the whole subject and @p
 * seed_prev_byte = the preceding byte — so `^` still fires only at the true
 * start (position 0) and `\b` sees the real left context, while reported
 * capture offsets come out ABSOLUTE (relative to the whole subject).
 *
 * @p budget, when not NULL, is the thread-steps left: the run's setup costs
 * the program's size (its work lists are cleared per run), each input byte
 * the threads it expands (its epsilon closure included) plus one, and the
 * run stops with @ref VELO_ERROR_REGEX_STEP_BUDGET once it is spent (NULL:
 * no limit). @p first_accept stops the run at its first accept, whose end
 * is then the EARLIEST one: for a caller that asks only whether, or by
 * when, anything matches (a `.*`-wrapped program never runs out of
 * threads, so without it the run reads to the end of the text).
 */
static velo_error_code_t
rx_run_buffer(const velo_regex_instr_t *code, size_t prog_size, bool icase,
              int ngroups, const char *text, size_t len,
              velo_regex_capture_t *submatch, bool *out_matched,
              size_t *out_end, int *out_token, size_t start_input_pos,
              int seed_prev_byte, int64_t *budget, bool first_accept)
{
    velo_regex_thread_t clist_stack[VELO_CONFIG_REGEX_MAX_THREADS];
    velo_regex_thread_t nlist_stack[VELO_CONFIG_REGEX_MAX_THREADS];
    int32_t cseen_stack[VELO_CONFIG_REGEX_MAX_INSTR];
    int32_t nseen_stack[VELO_CONFIG_REGEX_MAX_INSTR];
    rx_frame_t frames_stack[RX_STACK_NEED(VELO_CONFIG_REGEX_MAX_INSTR)];
    size_t caps_stack[RX_CAPS_STACK_SLOTS];

    size_t stride = submatch ? rx_row_slots(ngroups) : 0;
    size_t need_caps = 2 * prog_size * stride;
    rx_bufs_t heap = {0};
    rx_bufs_t b = {clist_stack,         nlist_stack,
                   cseen_stack,         nseen_stack,
                   frames_stack,        caps_stack,
                   RX_CAPS_STACK_SLOTS, (size_t)VELO_CONFIG_REGEX_MAX_INSTR};
    size_t *heap_caps = NULL;
    if (prog_size > (size_t)VELO_CONFIG_REGEX_MAX_INSTR) {
        if (!rx_bufs_alloc(&heap, prog_size, need_caps)) {
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        b = heap;
    } else if (need_caps > RX_CAPS_STACK_SLOTS) {
        heap_caps = malloc(need_caps * sizeof(size_t));
        if (heap_caps == NULL) {
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        b.caps = heap_caps;
        b.caps_slots = need_caps;
    }

    rx_run_t run;
    rx_run_open(&run, &b, code, prog_size, icase, ngroups, text, len, submatch,
                start_input_pos, seed_prev_byte, budget, first_accept);
    (void)rx_run_advance(&run, 0);
    if (run.rc == VELO_SUCCESS) {
        *out_matched = run.matched;
        *out_end = run.end;
        *out_token = run.token;
    }
    rx_bufs_free(&heap);
    free(heap_caps);
    return run.rc;
}

velo_error_code_t
velo_regex_exec(const velo_regex_t *program, const char *text, size_t len,
                velo_regex_match_t *out)
{
    if (!program || !text || !out) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }

    bool matched = false;
    size_t end = 0;
    int token = 0;
    velo_error_code_t e = rx_run_buffer(
        program->code, program->size, program->icase, program->ngroups, text,
        len, out->submatch, &matched, &end, &token, 0, -1, NULL, false);
    if (e != VELO_SUCCESS) {
        return e;
    }

    out->matched = matched;
    out->length = matched ? end : 0;
    out->token = token;
    return VELO_SUCCESS;
}

/* The one-call helpers and their program cache: a fragment of this
 * translation unit. */
#define VELO_REGEX_C_FRAGMENT
#include "velo/lib/regex_oneshot.inc"
#undef VELO_REGEX_C_FRAGMENT

/* The multi-rule scanner: a fragment of this translation unit. */
#define VELO_REGEX_C_FRAGMENT
#include "velo/lib/regex_scanner.inc"
#undef VELO_REGEX_C_FRAGMENT

/* ========================================================================== */
/* Streaming matcher coroutine                                                */
/* ========================================================================== */

/**
 * @brief Pulls the next subject byte from the mailbox, freeing chunks as they
 *        are exhausted. Returns false when no byte is currently available.
 */
static bool
rx_next_byte(velo_regex_task_t *t, char *out_char)
{
    velo_task_mailbox_t *mbox = velo_task_mailbox_of(&t->header.base);
    while (!velo_task_mailbox_is_empty(mbox)) {
        velo_message_envelope_t *env = velo_task_mailbox_peek(mbox);

        if (t->current_env_offset < env->payload_size) {
            *out_char = env->payload[t->current_env_offset];
            t->current_env_offset++;
            return true;
        }

        velo_task_mailbox_pop_discard(mbox);
        free(env);
        t->current_env_offset = 0;
    }
    return false;
}

/** @brief Saves live VM state back into the task across a yield/return. */
static void
rx_save_vm(velo_regex_task_t *t, const rx_vm_t *vm)
{
    t->clist = vm->clist;
    t->nlist = vm->nlist;
    if (vm->stride > 0) {
        t->clist_caps = vm->ccaps; /* the rows travel with their lists */
        t->nlist_caps = vm->ncaps;
    }
    t->clist_len = vm->clen;
    t->nlist_len = vm->nlen;
    t->matched = vm->have_match;
    t->match_end = vm->match_end;
    if (vm->stride > 0 && vm->have_match) {
        rx_capture_publish(vm); /* the best row's only home across a yield */
    }
    t->match_token = vm->match_token;
    t->prev_byte = vm->prev_byte;
}

velo_task_status_t
velo_regex_matcher_run(struct velo_task_header *self)
{
    velo_regex_task_t *t =
        VELO_CONTAINER_OF(self, velo_regex_task_t, header.base);

    /* Dedup arrays are indexed by instruction pc and sized to the program; the
     * stamps are per-step, so fresh-zeroed buffers each call are fine. Programs
     * up to MAX_INSTR use the stack (zero allocation — the common case); larger
     * ones, which compilation can now produce, heap-allocate and free before
     * returning. (That means a per-slice malloc/free for a >MAX_INSTR streaming
     * program — acceptable for that rare case; the stack path stays
     * alloc-free.) The caller-owned clist/nlist must likewise be sized to the
     * program; an undersized pair surfaces as
     * VELO_ERROR_REGEX_TOO_MANY_THREADS, not a buffer overrun (rx_add enforces
     * vm.cap before writing). */
    int32_t cseen_stack[VELO_CONFIG_REGEX_MAX_INSTR];
    int32_t nseen_stack[VELO_CONFIG_REGEX_MAX_INSTR];
    rx_frame_t frames_stack[RX_STACK_NEED(VELO_CONFIG_REGEX_MAX_INSTR)];
    int32_t *cseen = cseen_stack;
    int32_t *nseen = nseen_stack;
    rx_frame_t *frames = frames_stack;
    int32_t *heap_seen = NULL;
    rx_frame_t *heap_frames = NULL;
    size_t prog_size = t->program->size;
    if (prog_size > (size_t)VELO_CONFIG_REGEX_MAX_INSTR) {
        heap_seen = calloc(2 * prog_size, sizeof(int32_t));
        heap_frames = malloc(rx_stack_need(prog_size) * sizeof(rx_frame_t));
        if (heap_seen == NULL || heap_frames == NULL) {
            free(heap_seen);
            free(heap_frames);
            VELO_RAISE_EXCEPTION(&t->header.base, VELO_ERROR_OUT_OF_MEMORY,
                                 "regex dedup allocation failed");
            return VELO_TASK_STATUS_FAILURE;
        }
        cseen = heap_seen;
        nseen = heap_seen + prog_size;
        frames = heap_frames;
    } else {
        memset(cseen_stack, 0, prog_size * sizeof(int32_t));
        memset(nseen_stack, 0, prog_size * sizeof(int32_t));
    }

    rx_vm_t vm = {0};
    vm.code = t->program->code;
    vm.clist = t->clist;
    vm.nlist = t->nlist;
    vm.cap = t->list_capacity;
    vm.clen = t->clist_len;
    vm.nlen = t->nlist_len;
    vm.cseen = cseen;
    vm.nseen = nseen;
    vm.stack = frames;
    vm.stack_cap = rx_stack_need(prog_size);
    vm.icase = t->program->icase;
    vm.prev_byte = t->prev_byte;
    vm.submatch = t->submatch;
    /* Per-thread captures only when the caller supplied the row arrays (they
     * must survive yields, like the lists they parallel) and there is a group
     * beyond group 0; otherwise the legacy shared writes, exact for group 0. */
    if (t->clist_caps != NULL && t->nlist_caps != NULL) {
        vm.stride = rx_row_slots(t->program->ngroups);
        vm.ccaps = t->clist_caps;
        vm.ncaps = t->nlist_caps;
    }
    vm.have_match = t->matched;
    vm.match_end = t->match_end;
    vm.match_token = t->match_token;
    if (vm.stride > 0 && vm.have_match) {
        rx_capture_load(&vm); /* resume with the best accept's row */
    }

    velo_task_status_t status = VELO_TASK_STATUS_FAILURE;
    /* Bound the work done per scheduler slice: yield after this many bytes
     * even if more input is buffered, so the task never hogs the core. */
    size_t budget = VELO_CONFIG_REGEX_STEP_BUDGET;

    if (!t->started) {
        t->started = true;
        vm.clen = 0;
        if (!rx_add(vm.clist, &vm.clen, vm.cap, 0, RX_NORMAL, -1)) {
            VELO_RAISE_EXCEPTION(&t->header.base,
                                 VELO_ERROR_REGEX_TOO_MANY_THREADS,
                                 "regex thread limit exceeded");
            status = VELO_TASK_STATUS_FAILURE;
            goto done;
        }
        for (size_t s = 0; s < vm.stride; s++) {
            vm.ccaps[s] = RX_CAP_UNSET; /* the seed has captured nothing */
        }
    }

    for (;;) {
        char c;
        if (budget == 0) {
            rx_save_vm(t, &vm);
            status = VELO_TASK_STATUS_YIELD;
            goto done;
        }
        if (!rx_next_byte(t, &c)) {
            rx_save_vm(t, &vm);
            status = VELO_TASK_STATUS_YIELD;
            goto done;
        }

        if (!rx_vm_step(&vm, (unsigned char)c, t->input_pos, c == '\0')) {
            rx_save_vm(t, &vm);
            VELO_RAISE_EXCEPTION(&t->header.base,
                                 VELO_ERROR_REGEX_TOO_MANY_THREADS,
                                 "regex thread limit exceeded");
            status = VELO_TASK_STATUS_FAILURE;
            goto done;
        }

        if (c == '\0') {
            /* End-of-text sentinel: report the leftmost-longest result. */
            rx_save_vm(t, &vm);
            status = vm.have_match ? VELO_TASK_STATUS_SUCCESS
                                   : VELO_TASK_STATUS_FAILURE;
            if (!vm.have_match) {
                VELO_RAISE_EXCEPTION(&t->header.base, VELO_ERROR_REGEX_NO_MATCH,
                                     "input did not match pattern");
            }
            goto done;
        }

        rx_vm_swap(&vm);
        vm.prev_byte = (unsigned char)c;
        t->input_pos++;
        budget--;

        if (vm.clen == 0) {
            /* No thread can advance; the recorded match (if any) is final. */
            rx_save_vm(t, &vm);
            status = vm.have_match ? VELO_TASK_STATUS_SUCCESS
                                   : VELO_TASK_STATUS_FAILURE;
            if (!vm.have_match) {
                VELO_RAISE_EXCEPTION(&t->header.base, VELO_ERROR_REGEX_NO_MATCH,
                                     "input did not match pattern");
            }
            goto done;
        }
    }

done:
    free(heap_seen); /* NULL on the stack fast path; free is a no-op */
    free(heap_frames);
    return status;
}

void
velo_regex_task_init(velo_regex_task_t *task, const velo_regex_t *program,
                     velo_regex_thread_t *clist, velo_regex_thread_t *nlist,
                     size_t capacity)
{
    if (!task) {
        return;
    }

    task->program = program;
    task->current_env_offset = 0;
    task->input_pos = 0;
    task->started = false;
    task->matched = false;
    task->match_token = 0;
    task->match_end = 0;
    task->prev_byte = -1;

    task->clist = clist;
    task->nlist = nlist;
    task->list_capacity = capacity;
    task->clist_len = 0;
    task->nlist_len = 0;
    task->clist_caps = NULL; /* shared captures until rows are supplied */
    task->nlist_caps = NULL;

    for (size_t i = 0; i < VELO_CONFIG_REGEX_MAX_GROUPS; i++) {
        task->submatch[i].start = 0;
        task->submatch[i].end = 0;
        task->submatch[i].valid = false;
    }

    task->header.base.run_fn = velo_regex_matcher_run;
    /* Stamp the messaging tier: the matcher consumes subject bytes from its
     * mailbox, so it is a valid velo_task_send target. The caller zero-inits
     * the struct and initialises the mailbox separately (see regex.h).
     *
     * THE ZERO-INIT IS LOAD-BEARING, and increasingly so: this is the one site
     * that raises the tier by hand instead of through
     * velo_messaging_task_header_init / velo_task_promote_messaging, so it gets
     * none of the field initialisation they do. The tier now covers more than
     * the mailbox (the nursery-stack head, backlog #60), and every field it
     * covers must already be zero when this line runs. Assert it rather than
     * trust the comment — a future messaging-tier field would otherwise reach a
     * task header that never initialised it. */
    assert(task->header.nurseries == NULL &&
           "velo_regex_matcher_init: the caller must zero-init the header "
           "before the tier is stamped by hand");
    task->header.base.tier = VELO_TASK_TIER_MESSAGING;
}

size_t
velo_regex_capture_row_slots(const velo_regex_t *program)
{
    return program ? rx_row_slots(program->ngroups) : 0;
}

void
velo_regex_task_set_capture_rows(velo_regex_task_t *task, size_t *clist_caps,
                                 size_t *nlist_caps)
{
    if (!task) {
        return;
    }
    task->clist_caps = clist_caps;
    task->nlist_caps = nlist_caps;
}
