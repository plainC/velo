/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/formats/json.h"

#include <stdio.h>
#include <stdlib.h>

#include "velo/task.h"
#include "velo/types.h"
#include "velo/utils/log.h"

/* Test seam: tests that #include this file define it to observe each finished
 * token (the task, its kind, and its preview view). A no-op in production. */
#ifndef VELO_JSON_TOKEN_HOOK
#define VELO_JSON_TOKEN_HOOK(task, kind, token) ((void)0)
#endif

/* Outcome of advancing the token in progress. */
typedef enum {
    JSON_SCAN_DONE,      /* the token is complete; its preview is in token */
    JSON_SCAN_NEED_MORE, /* the mailbox ran dry mid-token; state is saved */
    JSON_SCAN_ERROR,     /* malformed token; the exception is raised */
} json_scan_result_t;

/* Where a number or literal token is in its grammar (task->scan_num). The
 * accepting states are ZERO, INT, FRAC and EXP (and LITERAL once the word is
 * complete). */
enum {
    JSON_NUM_START,
    JSON_NUM_MINUS, /* "-": a digit must follow */
    JSON_NUM_ZERO,  /* a lone leading 0 */
    JSON_NUM_INT,   /* 1-9 then digits */
    JSON_NUM_DOT,   /* "1.": a digit must follow */
    JSON_NUM_FRAC,
    JSON_NUM_E,     /* "1e": a digit or sign must follow */
    JSON_NUM_ESIGN, /* "1e+": a digit must follow */
    JSON_NUM_EXP,
    JSON_NUM_LITERAL, /* true / false / null, matched against its word */
};

/* Appends one scanned token byte to the task's copy-out preview buffer,
 * truncating once full, and counts it toward the token's full length. Keeps
 * token views off (potentially freed) envelope memory. */
static void
token_preview_push(velo_json_task_t *task, char c)
{
    if (task->scan_length < sizeof(task->token_text) - 1) {
        task->token_text[task->scan_length] = c;
    }
    task->scan_length++;
}

/* Finalises the preview: NUL-terminates and reports the (possibly truncated)
 * preview length. */
static void
token_preview_finish(velo_json_task_t *task, velo_json_token_t *token)
{
    size_t len = task->scan_length < sizeof(task->token_text) - 1
                     ? task->scan_length
                     : sizeof(task->token_text) - 1;
    task->token_text[len] = '\0';
    token->ptr = task->token_text;
    token->length = len;
}

/* Starts a token of the given kind. Every partial-token field is reset here,
 * so a token never inherits state from the one before it. */
static void
token_begin(velo_json_task_t *task, velo_json_scan_kind_t kind)
{
    task->scan_kind = (uint8_t)kind;
    task->scan_in_escape = false;
    task->scan_hex_left = 0;
    task->scan_high = 0;
    task->scan_length = 0;
    task->scan_num = JSON_NUM_START;
}

/* Raises a syntax error reported at input offset at (also kept in
 * error_offset for callers that read the position, not the message). */
static void
json_raise_at(velo_json_task_t *task, size_t at, const char *what)
{
    char msg[128];
    task->error_offset = at;
    (void)snprintf(msg, sizeof(msg), "%s at byte %zu", what, at);
    VELO_RAISE_EXCEPTION(&task->header.base, VELO_ERROR_JSON_SYNTAX, msg);
}

/* Raises a syntax error at the byte read last. */
static velo_task_status_t
json_fail(velo_json_task_t *task, const char *what)
{
    json_raise_at(task, task->input_offset - 1, what);
    return VELO_TASK_STATUS_FAILURE;
}

// Yield-safe character extraction over the task mailbox (public mailbox API:
// peek the front envelope, advance within it, and pop+free it once exhausted).
// A byte handed back by the primitive scanner is returned first.
static bool
get_next_byte(velo_json_task_t *task, char *out_char)
{
    if (task->has_pushback) {
        task->has_pushback = false;
        *out_char = task->pushback;
        return true;
    }

    velo_task_mailbox_t *mbox = velo_task_mailbox_of(&task->header.base);

    while (!velo_task_mailbox_is_empty(mbox)) {
        velo_message_envelope_t *env = velo_task_mailbox_peek(mbox);

        if (task->await_end && env->message_type == VELO_JSON_MSG_END) {
            // The end mark is framed by its type; mailbox order puts it after
            // every data envelope sent before it.
            task->input_ended = true;
            velo_task_mailbox_pop_discard(mbox);
            free(env);
            task->current_env_offset = 0;
            return false;
        }

        if (task->current_env_offset < env->payload_size) {
            *out_char = env->payload[task->current_env_offset];
            task->current_env_offset++;
            task->input_offset++;
            return true;
        }

        // Active chunk exhaustively consumed; discard it and move on.
        velo_task_mailbox_pop_discard(mbox);
        free(env);
        task->current_env_offset = 0;
    }
    return false; // Mailbox empty. Coroutine will yield.
}

static bool
is_hex_digit(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
           (c >= 'A' && c <= 'F');
}

static uint32_t
hex_value(char c)
{
    if (c >= '0' && c <= '9') {
        return (uint32_t)(c - '0');
    }
    return (uint32_t)((c | 0x20) - 'a' + 10);
}

/* Appends code point cp (at most U+10FFFF, never a surrogate) as UTF-8. */
static void
token_preview_push_utf8(velo_json_task_t *task, uint32_t cp)
{
    if (cp < 0x80) {
        token_preview_push(task, (char)cp);
    } else if (cp < 0x800) {
        token_preview_push(task, (char)(0xC0 | (cp >> 6)));
        token_preview_push(task, (char)(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        token_preview_push(task, (char)(0xE0 | (cp >> 12)));
        token_preview_push(task, (char)(0x80 | ((cp >> 6) & 0x3F)));
        token_preview_push(task, (char)(0x80 | (cp & 0x3F)));
    } else {
        token_preview_push(task, (char)(0xF0 | (cp >> 18)));
        token_preview_push(task, (char)(0x80 | ((cp >> 12) & 0x3F)));
        token_preview_push(task, (char)(0x80 | ((cp >> 6) & 0x3F)));
        token_preview_push(task, (char)(0x80 | (cp & 0x3F)));
    }
}

/* Takes the UTF-16 code unit a finished \uXXXX escape spelled. A high
 * surrogate waits for the low one the very next escape must spell; the pair
 * becomes one code point. Any other surrogate is unpaired: false, raised at
 * the escape that cannot be paired. */
static bool
string_take_code_unit(velo_json_task_t *task)
{
    uint32_t unit = task->scan_code;
    bool is_low = unit >= 0xDC00 && unit <= 0xDFFF;
    if (task->scan_high != 0) {
        if (!is_low) {
            json_raise_at(task, task->scan_high_at,
                          "Unpaired high surrogate in \\u escape");
            return false;
        }
        token_preview_push_utf8(
            task, 0x10000 + (((uint32_t)task->scan_high - 0xD800) << 10) +
                      (unit - 0xDC00));
        task->scan_high = 0;
    } else if (unit >= 0xD800 && unit <= 0xDBFF) {
        task->scan_high = (uint16_t)unit;
        task->scan_high_at = task->scan_escape_at;
    } else if (is_low) {
        json_raise_at(task, task->scan_escape_at,
                      "Unpaired low surrogate in \\u escape");
        return false;
    } else {
        token_preview_push_utf8(task, unit);
    }
    return true;
}

/* The byte a one-character escape stands for, or 0 if c is not one. */
static char
simple_escape_value(char c)
{
    switch (c) {
    case '"':
    case '\\':
    case '/':
        return c;
    case 'b':
        return '\b';
    case 'f':
        return '\f';
    case 'n':
        return '\n';
    case 'r':
        return '\r';
    case 't':
        return '\t';
    default:
        return 0;
    }
}

// Advances a quoted string up to and including its closing quote, decoding it
// into the task's token buffer — never aliasing envelope memory, which
// get_next_byte frees as the string spans envelopes. Escapes become the bytes
// they stand for, a \u escape UTF-8. Resumable: the escape state is the
// task's, so a string may span any number of yields, including one inside an
// escape or between the two halves of a surrogate pair.
static json_scan_result_t
consume_string(velo_json_task_t *task, velo_json_token_t *token)
{
    char c;
    while (get_next_byte(task, &c)) {
        if (task->scan_hex_left > 0) {
            if (!is_hex_digit(c)) {
                json_raise_at(task, task->input_offset - 1,
                              "Expected four hex digits after \\u");
                return JSON_SCAN_ERROR;
            }
            task->scan_code = (task->scan_code << 4) | hex_value(c);
            if (--task->scan_hex_left == 0 && !string_take_code_unit(task)) {
                return JSON_SCAN_ERROR;
            }
            continue;
        }
        if (task->scan_in_escape) {
            task->scan_in_escape = false;
            if (c == 'u') {
                task->scan_hex_left = 4;
                task->scan_code = 0;
                continue;
            }
            if (task->scan_high != 0) {
                json_raise_at(task, task->scan_high_at,
                              "Unpaired high surrogate in \\u escape");
                return JSON_SCAN_ERROR;
            }
            char value = simple_escape_value(c);
            if (value == 0) {
                json_raise_at(task, task->input_offset - 1,
                              "Invalid string escape sequence");
                return JSON_SCAN_ERROR;
            }
            token_preview_push(task, value);
            continue;
        }
        if (c == '\\') {
            task->scan_in_escape = true;
            task->scan_escape_at = task->input_offset - 1;
            continue;
        }
        if (task->scan_high != 0) {
            json_raise_at(task, task->scan_high_at,
                          "Unpaired high surrogate in \\u escape");
            return JSON_SCAN_ERROR;
        }
        if (c == '"') {
            token_preview_finish(task, token);
            return JSON_SCAN_DONE;
        }
        if ((unsigned char)c < 0x20) {
            json_raise_at(task, task->input_offset - 1,
                          "Control character in string");
            return JSON_SCAN_ERROR;
        }
        token_preview_push(task, c);
    }
    return JSON_SCAN_NEED_MORE;
}

/* True for a byte that can continue a number or a true/false/null literal;
 * any other byte ends the primitive and is judged by the structural parser. */
static bool
is_primitive_byte(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
           (c >= 'A' && c <= 'Z') || c == '+' || c == '-' || c == '.';
}

/* True for a byte that can start a scalar value. */
static bool
is_value_start(char c)
{
    return c == '"' || c == '-' || (c >= '0' && c <= '9') || c == 't' ||
           c == 'f' || c == 'n';
}

/* The word a literal token starting with first spells. */
static const char *
literal_word(char first)
{
    return first == 't' ? "true" : first == 'f' ? "false" : "null";
}

static bool
is_digit(char c)
{
    return c >= '0' && c <= '9';
}

/* Moves the number grammar from state on byte c (JSON: -? (0|[1-9][0-9]*)
 * (.[0-9]+)? ([eE][+-]?[0-9]+)?); -1 if c cannot follow. */
static int
number_next(int state, char c)
{
    switch (state) {
    case JSON_NUM_START:
        return c == '-'      ? JSON_NUM_MINUS
               : c == '0'    ? JSON_NUM_ZERO
               : is_digit(c) ? JSON_NUM_INT
                             : -1;
    case JSON_NUM_MINUS:
        return c == '0' ? JSON_NUM_ZERO : is_digit(c) ? JSON_NUM_INT : -1;
    case JSON_NUM_ZERO:
        return c == '.'                 ? JSON_NUM_DOT
               : (c == 'e' || c == 'E') ? JSON_NUM_E
                                        : -1;
    case JSON_NUM_INT:
        return is_digit(c)              ? JSON_NUM_INT
               : c == '.'               ? JSON_NUM_DOT
               : (c == 'e' || c == 'E') ? JSON_NUM_E
                                        : -1;
    case JSON_NUM_FRAC:
        return is_digit(c)              ? JSON_NUM_FRAC
               : (c == 'e' || c == 'E') ? JSON_NUM_E
                                        : -1;
    case JSON_NUM_EXP:
        return is_digit(c) ? JSON_NUM_EXP : -1;
    case JSON_NUM_DOT:
        return is_digit(c) ? JSON_NUM_FRAC : -1;
    case JSON_NUM_E:
        return (c == '+' || c == '-') ? JSON_NUM_ESIGN
               : is_digit(c)          ? JSON_NUM_EXP
                                      : -1;
    case JSON_NUM_ESIGN:
        return is_digit(c) ? JSON_NUM_EXP : -1;
    default:
        return -1;
    }
}

/* Judges byte c, the next of the primitive in progress (first byte already
 * taken). False if c cannot continue a JSON number or literal. */
static bool
primitive_accept(velo_json_task_t *task, char c)
{
    if (task->scan_num == JSON_NUM_LITERAL) {
        const char *word = literal_word(task->token_text[0]);
        return word[task->scan_length] != '\0' && c == word[task->scan_length];
    }
    int next = number_next(task->scan_num, c);
    if (next < 0) {
        return false;
    }
    task->scan_num = (uint8_t)next;
    return true;
}

/* True if the primitive can end here (a complete number or literal). */
static bool
primitive_complete(const velo_json_task_t *task)
{
    switch (task->scan_num) {
    case JSON_NUM_ZERO:
    case JSON_NUM_INT:
    case JSON_NUM_FRAC:
    case JSON_NUM_EXP:
        return true;
    case JSON_NUM_LITERAL:
        return literal_word(task->token_text[0])[task->scan_length] == '\0';
    default:
        return false;
    }
}

// Advances a scalar primitive (number/bool/null) up to the next delimiter. The
// delimiter is read like any other byte — so the scan crosses envelope
// boundaries and yields freely — and then handed back through the task's
// one-byte pushback for the structural state machine to consume. Every byte is
// checked against the number / literal grammar as it arrives, so an error is
// reported at the same offset wherever the input is split.
static json_scan_result_t
consume_primitive(velo_json_task_t *task, velo_json_token_t *token)
{
    char c;
    while (get_next_byte(task, &c)) {
        if (!is_primitive_byte(c)) {
            if (!primitive_complete(task)) {
                json_raise_at(task, task->input_offset - 1,
                              "Malformed number or literal");
                return JSON_SCAN_ERROR;
            }
            task->pushback = c;
            task->has_pushback = true;
            token_preview_finish(task, token);
            return JSON_SCAN_DONE;
        }
        if (!primitive_accept(task, c)) {
            json_raise_at(task, task->input_offset - 1,
                          "Malformed number or literal");
            return JSON_SCAN_ERROR;
        }
        token_preview_push(task, c);
    }
    return JSON_SCAN_NEED_MORE;
}

/* Starts the scalar or string value whose first byte is c (already read). */
static void
value_token_begin(velo_json_task_t *task, char c)
{
    if (c == '"') {
        token_begin(task, VELO_JSON_SCAN_STRING);
    } else {
        token_begin(task, VELO_JSON_SCAN_PRIMITIVE);
        task->scan_num = c == 't' || c == 'f' || c == 'n'
                             ? JSON_NUM_LITERAL
                             : (uint8_t)number_next(JSON_NUM_START, c);
        token_preview_push(task, c);
    }
}

/* The parser's two coroutine stacks, declared for runtime provisioning (the
 * storage spec — docs/task-storage-spec.md). They grow from the task arena past
 * the initial VELO_CONFIG_JSON_MAX_DEPTH, so deep nesting does not overflow,
 * up to VELO_CONFIG_JSON_DEPTH_LIMIT frames.
 */
#if VELO_CONFIG_JSON_DEPTH_LIMIT < 1
#error "VELO_CONFIG_JSON_DEPTH_LIMIT must be at least 1"
#endif
#define JSON_STK_STATE 0 /* uintptr_t resume points */
#define JSON_STK_DATA 1  /* velo_json_stack_frame_t per nesting level */
static const velo_task_stack_spec_t json_parser_stacks[] = {
    {"state", sizeof(uintptr_t), VELO_CONFIG_JSON_MAX_DEPTH},
    {"data", sizeof(velo_json_stack_frame_t), VELO_CONFIG_JSON_MAX_DEPTH},
};

/* Pushes a new container frame for the opening byte c ('{' or '['). Its step
 * sits on top of the enclosing container's, which stays put until the new
 * container closes. */
#define JSON_OPEN_CONTAINER(self, c)                                           \
    do {                                                                       \
        bool json__obj = (c) == '{';                                           \
        velo_json_stack_frame_t json__frame = {                                \
            .type = json__obj ? VELO_CONTAINER_OBJECT : VELO_CONTAINER_ARRAY,  \
            .current_step = json__obj ? VELO_EXPECT_KEY_OR_END                 \
                                      : VELO_EXPECT_ARRAY_VALUE_OR_END};       \
        VELO_TASK_STORE_PUSH((self), JSON_STK_DATA, velo_json_stack_frame_t,   \
                             json__frame);                                     \
        VELO_TASK_STORE_PUSH((self), JSON_STK_STATE, uintptr_t,                \
                             (uintptr_t)json__frame.current_step);             \
    } while (0)

/* The mailbox ran dry mid-document: wait for more, or, once the caller has
 * declared the end of input, the document is truncated. */
static velo_task_status_t
json_starved(velo_json_task_t *task)
{
    if (task->await_end && task->input_ended) {
        json_raise_at(task, task->input_offset, "Unexpected end of input");
        return VELO_TASK_STATUS_FAILURE;
    }
    return VELO_TASK_STATUS_YIELD;
}

/* The root has closed: every byte delivered after it must be whitespace. With
 * await_end the document is complete only at the declared end of input, so
 * bytes delivered after a yield are judged too; without it the stream has no
 * end marker and bytes not yet delivered are not read. */
static velo_task_status_t
root_trailer(velo_json_task_t *task)
{
    char c;
    task->root_closed = true;
    while (get_next_byte(task, &c)) {
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
            return json_fail(task, "Unexpected data after the root value");
        }
    }
    if (task->await_end && !task->input_ended) {
        return VELO_TASK_STATUS_YIELD;
    }
    return VELO_TASK_STATUS_SUCCESS;
}

velo_task_status_t
velo_json_parser_run(struct velo_task_header *self)
{
    velo_json_task_t *task =
        VELO_CONTAINER_OF(self, velo_json_task_t, header.base);
    char c;
    velo_json_token_t token;

    VELO_TASK_INFO(0, 1, 0, "json", "Streaming JSON parser",
                   .storage = {.stacks = json_parser_stacks, .stack_count = 2});
    /* Not an ENTRY-dispatch task (its own state stack drives the steps), so
     * answer an info-probe and provision its storage by hand. */
    if (self->sched_state == VELO_TASK_STATUS_INFO) {
        tl_velo_task_info = &velo__task_info;
        return VELO_TASK_STATUS_SUCCESS;
    }
    velo_task_storage_ensure(self, &velo__task_info);

    /* The state stack holds exactly one step per open container (the data
     * stack its frame), so the top is the innermost container's next step. */
    while (1) {
        if (task->root_closed) {
            return root_trailer(task);
        }
        uintptr_t current_step = VELO_EXPECT_KEY_OR_END;
        if (!VELO_TASK_STORE_IS_EMPTY(JSON_STK_STATE)) {
            VELO_TASK_STORE_PEEK(self, JSON_STK_STATE, uintptr_t, current_step);
        }
        /* Set when a value (scalar, or a container just closed) completes
         * inside the container now on top; its step advances below. */
        bool value_done = false;

        /* A token in progress resumes BEFORE any new byte is read: its scan
         * may have stopped at an empty mailbox (a yield) or crossed any number
         * of envelopes, and its partial state is the task's, not this run's.
         * The state stack is untouched while a token is scanned, so
         * current_step is still the step that started it. */
        if (task->scan_kind != VELO_JSON_SCAN_NONE) {
            velo_json_scan_kind_t kind = (velo_json_scan_kind_t)task->scan_kind;
            json_scan_result_t r = kind == VELO_JSON_SCAN_STRING
                                       ? consume_string(task, &token)
                                       : consume_primitive(task, &token);
            if (r == JSON_SCAN_NEED_MORE) {
                return json_starved(task);
            }
            if (r == JSON_SCAN_ERROR) {
                return VELO_TASK_STATUS_FAILURE;
            }
            task->scan_kind = (uint8_t)VELO_JSON_SCAN_NONE;
            VELO_JSON_TOKEN_HOOK(task, kind, &token);

            if (current_step == VELO_EXPECT_KEY_OR_END ||
                current_step == VELO_EXPECT_KEY) {
                VELO_DEBUG("Identified key reference: \"%.*s\"",
                           (int)token.length, token.ptr);
                task->verified_keys_count++;
                VELO_TASK_STORE_DROP(self, JSON_STK_STATE);
                VELO_TASK_STORE_PUSH(self, JSON_STK_STATE, uintptr_t,
                                     (uintptr_t)VELO_EXPECT_COLON);
                continue;
            }
            VELO_DEBUG("Collected scalar value: %.*s", (int)token.length,
                       token.ptr);
            value_done = true;
        } else {
            if (!get_next_byte(task, &c)) {
                return json_starved(task);
            }
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                continue;
            }

            if (VELO_TASK_STORE_IS_EMPTY(JSON_STK_DATA)) {
                if (c != '{' && c != '[') {
                    return json_fail(task, "Root element must be an object "
                                           "or an array");
                }
                JSON_OPEN_CONTAINER(self, c);
                continue;
            }

            bool closes = false;
            uintptr_t next_step = current_step;
            switch ((velo_parser_step_t)current_step) {

            case VELO_EXPECT_KEY_OR_END:
            case VELO_EXPECT_KEY:
                if (c == '"') {
                    /* The key is scanned at the loop top. */
                    token_begin(task, VELO_JSON_SCAN_STRING);
                } else if (c == '}' && current_step == VELO_EXPECT_KEY_OR_END) {
                    closes = true;
                } else if (c == '}') {
                    return json_fail(task, "Trailing comma before '}'");
                } else {
                    return json_fail(task, "Expected a string key");
                }
                break;

            case VELO_EXPECT_COLON:
                if (c != ':') {
                    return json_fail(task, "Expected ':' after an object key");
                }
                next_step = VELO_EXPECT_VALUE;
                break;

            case VELO_EXPECT_ARRAY_VALUE_OR_END:
            case VELO_EXPECT_ARRAY_VALUE:
            case VELO_EXPECT_VALUE:
                if (c == '{' || c == '[') {
                    if (VELO_TASK_STORE_SIZE(JSON_STK_DATA,
                                             velo_json_stack_frame_t) >=
                        VELO_CONFIG_JSON_DEPTH_LIMIT) {
                        return json_fail(task, "Nesting too deep");
                    }
                    JSON_OPEN_CONTAINER(self, c);
                } else if (is_value_start(c)) {
                    value_token_begin(task, c); /* scanned at the loop top */
                } else if (c == ']' &&
                           current_step == VELO_EXPECT_ARRAY_VALUE_OR_END) {
                    closes = true;
                } else if (c == ']' &&
                           current_step == VELO_EXPECT_ARRAY_VALUE) {
                    return json_fail(task, "Trailing comma before ']'");
                } else {
                    return json_fail(task, "Expected a value");
                }
                break;

            case VELO_EXPECT_COMMA_OR_END:
            case VELO_EXPECT_ARRAY_COMMA_OR_END: {
                bool in_object = current_step == VELO_EXPECT_COMMA_OR_END;
                if (c == ',') {
                    next_step =
                        in_object ? VELO_EXPECT_KEY : VELO_EXPECT_ARRAY_VALUE;
                } else if (c == (in_object ? '}' : ']')) {
                    closes = true;
                } else {
                    return json_fail(
                        task, in_object ? "Expected ',' or '}' after a member"
                                        : "Expected ',' or ']' after an "
                                          "element");
                }
                break;
            }
            }
            if (next_step != current_step) {
                VELO_TASK_STORE_DROP(self, JSON_STK_STATE);
                VELO_TASK_STORE_PUSH(self, JSON_STK_STATE, uintptr_t,
                                     next_step);
            }
            if (!closes) {
                continue;
            }
            /* The innermost container closed: pop its frame and step. The
             * root closing ends the document; any other container is a
             * finished value of the one now on top. */
            VELO_TASK_STORE_DROP(self, JSON_STK_DATA);
            VELO_TASK_STORE_DROP(self, JSON_STK_STATE);
            if (VELO_TASK_STORE_IS_EMPTY(JSON_STK_STATE)) {
                return root_trailer(task);
            }
            VELO_TASK_STORE_PEEK(self, JSON_STK_STATE, uintptr_t, current_step);
            value_done = true;
        }

        if (value_done) {
            task->verified_values_count++;
            VELO_TASK_STORE_DROP(self, JSON_STK_STATE);
            VELO_TASK_STORE_PUSH(
                self, JSON_STK_STATE, uintptr_t,
                (uintptr_t)(current_step == VELO_EXPECT_VALUE
                                ? VELO_EXPECT_COMMA_OR_END
                                : VELO_EXPECT_ARRAY_COMMA_OR_END));
        }
    }
}
