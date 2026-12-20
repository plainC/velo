/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file json.h
 * @brief Streaming JSON parser implemented as a multi-stack Velo coroutine.
 *
 * Defines @ref velo_json_task_t — a concrete task that parses a JSON payload
 * delivered via the task mailbox, emitting parse events without allocating any
 * heap memory during the parse loop.
 *
 * The root is an object or an array; objects and arrays nest inside each
 * other up to @c VELO_CONFIG_JSON_DEPTH_LIMIT open containers (the root is
 * the first); the next opening bracket is a syntax error ("Nesting too
 * deep") at that bracket.
 *
 * Separators are strict: a missing, leading, doubled or trailing comma
 * (`[1 2]`, `[,1]`, `[1,,2]`, `{"a":1,}`, `[,]`) is a syntax error, as is a
 * byte that cannot start a value. On any syntax error
 * @ref velo_json_task_t::error_offset is the zero-based input offset of the
 * offending byte, which the exception message repeats.
 *
 * Scalars follow JSON's grammar: a number is `-? (0|[1-9][0-9]*) (.[0-9]+)?
 * ([eE][+-]?[0-9]+)?` and a literal is exactly `true`, `false` or `null`;
 * a raw byte below 0x20 inside a string is an error. After the root closes,
 * every byte already delivered must be whitespace. By default the stream has
 * no end marker, so bytes delivered after the parser has returned SUCCESS are
 * not read; set @ref velo_json_task_t::await_end for an explicit end (see "End
 * of input"). All of these, and "Nesting too deep", report the
 * offending byte in @ref velo_json_task_t::error_offset.
 *
 * ### Coroutine stacks
 * The parser keeps two coroutine stacks — a `state` stack of @c uintptr_t
 * resume addresses and a `data` stack of @ref velo_json_stack_frame_t
 * per-nesting-level frames. They are declared in the parser's @c VELO_TASK_INFO
 * storage spec and **provisioned and grown by the runtime** (see
 * docs/task-storage-spec.md), so deep nesting past the initial
 * @c VELO_CONFIG_JSON_MAX_DEPTH does not overflow, up to
 * @c VELO_CONFIG_JSON_DEPTH_LIMIT. The caller supplies no stack buffers.
 *
 * ### Resumability
 * Input may be cut anywhere: a key, string value or scalar may span any number
 * of envelopes and any number of yields (an empty mailbox mid-token). The token
 * in progress is task state (@ref velo_json_scan_kind_t and the @c scan_*
 * fields), resumed before the next run reads a new byte; a scalar's closing
 * delimiter is handed back through a one-byte pushback rather than peeked
 * from the next envelope.
 *
 * ### End of input
 * With @c await_end set (before the first run) the parser does not report
 * SUCCESS at the root's closing byte: it keeps yielding until an envelope of
 * type @ref VELO_JSON_MSG_END (any payload, from any thread, via
 * `velo_task_send`) reaches the front of the mailbox. Mailbox order puts it
 * after every data envelope sent before it, so a non-whitespace byte
 * delivered at any time before the end mark is refused, however the input was
 * split across yields. A document cut short at the end mark is a syntax error
 * ("Unexpected end of input") reported at the input length. Without
 * @c await_end the end type is not consulted and the behaviour is the
 * stream-without-end one above.
 *
 * ### Strings
 * A string token is decoded: an escape becomes the byte it stands for and a
 * @c \uXXXX escape its UTF-8, a surrogate pair (@c \uD83D\uDE00) one code
 * point. A lone or reversed surrogate is a syntax error reported at the
 * unpaired escape's backslash. Other bytes pass through unchanged.
 *
 * ### Usage
 * @code
 * velo_json_task_t task = {0};
 * // The parser reads input bytes from its mailbox, so it is messaging-tier:
 * // this stamps the tier and allocates the mailbox (and wires run_fn).
 * velo_messaging_task_header_init(&task.header, MY_TASK_TYPE,
 *                                 velo_json_parser_run);
 * // … deliver chunks into task.header.mailbox, then drive
 * //   task.header.base.run_fn until it reports SUCCESS …
 * // For a hand-driven task (no scheduler/velo_task_destroy), reclaim the
 * // runtime-provisioned stacks with
 * velo_task_storage_release(&task.header.base).
 * @endcode
 */
#ifndef VELO_JSON_H
#define VELO_JSON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/macros.h"
#include "velo/types.h"

/* VELO_CONFIG_JSON_MAX_DEPTH is defined in velo/config.h */

/** @c message_type of the envelope that marks the end of input (see "End of
 *  input"); every other envelope carries document bytes. */
#define VELO_JSON_MSG_END 0x4A4E

/**
 * @enum velo_container_type_t
 * @brief Distinguishes JSON objects from JSON arrays on the data stack.
 */
typedef enum {
    VELO_CONTAINER_OBJECT,
    VELO_CONTAINER_ARRAY
} velo_container_type_t;

/**
 * @enum velo_parser_step_t
 * @brief Intra-container parser state saved per nesting level.
 *
 * Each @ref velo_json_stack_frame_t records which token the parser expects next
 * within that nesting context, allowing the coroutine to resume mid-object or
 * mid-array after a yield.
 */
typedef enum {
    VELO_EXPECT_KEY_OR_END,   /**< Object: waiting for a key or closing brace.*/
    VELO_EXPECT_COLON,        /**< Object: waiting for the colon after a key. */
    VELO_EXPECT_VALUE,        /**< Object: waiting for the value after colon. */
    VELO_EXPECT_COMMA_OR_END, /**< Object: waiting for comma or closing brace.*/
    VELO_EXPECT_ARRAY_VALUE_OR_END, /**< Array: waiting for a value or closing
                                       bracket.*/
    VELO_EXPECT_KEY,         /**< Object: waiting for a key after a comma. */
    VELO_EXPECT_ARRAY_VALUE, /**< Array: waiting for a value after a comma. */
    VELO_EXPECT_ARRAY_COMMA_OR_END, /**< Array: waiting for a comma or closing
                                       bracket. */
} velo_parser_step_t;

/**
 * @struct velo_json_stack_frame_t
 * @brief Per-nesting-level tracking frame stored on the data stack.
 *
 * One frame is pushed onto the `data` stack for each open object or array. It
 * records the container kind and the step it opened with; the live step is
 * the container's entry on the `state` stack.
 */
typedef struct {
    velo_container_type_t
        type; /**< Whether this level is an object or array. */
    velo_parser_step_t
        current_step; /**< The step this container opened with. */
} velo_json_stack_frame_t;

/**
 * @enum velo_json_scan_kind_t
 * @brief Which token, if any, the parser is part-way through scanning.
 *
 * A key, string value or scalar token may span any number of envelopes and any
 * number of yields (an empty mailbox mid-token). Its partial state lives in the
 * task
 * (@ref velo_json_task_t::scan_kind and the @c scan_* fields beside it), so a
 * resumed run continues the token where the last one stopped instead of
 * restarting the scan and losing bytes taken from envelopes already freed.
 */
typedef enum {
    VELO_JSON_SCAN_NONE,      /**< Between tokens. */
    VELO_JSON_SCAN_STRING,    /**< In a quoted string; opening quote taken. */
    VELO_JSON_SCAN_PRIMITIVE, /**< In a number / @c true / @c false / @c null.
                               */
} velo_json_scan_kind_t;

/** Capacity of the per-task token preview buffer (bytes; longer tokens are
 *  truncated for the preview — see @ref velo_json_task_t::token_text). */
#define VELO_JSON_TOKEN_PREVIEW_MAX 64

/**
 * @struct velo_json_token_t
 * @brief View of the most recently scanned key/scalar token.
 *
 * @c ptr references the task's own @ref velo_json_task_t::token_text buffer
 * (the scanned bytes are copied out as the token is read — never an alias into
 * mailbox envelope memory, which may be freed mid-scan when a token spans
 * envelopes). The view is intended for diagnostics; @c length is the preview
 * length and the buffer is always NUL-terminated. A string's preview holds
 * decoded bytes: it may end mid-UTF-8 sequence and may contain a NUL.
 */
typedef struct {
    const char *ptr; /**< Pointer into the task's token preview buffer. */
    size_t length;   /**< Number of bytes in the preview (NUL-terminated). */
} velo_json_token_t;

/*
 * The block below is intentionally disabled. It was the initial standalone
 * prototype of the parser that hard-coded local definitions of
 * velo_message_envelope_t, velo_task_mailbox_t, and velo_task_header to allow
 * the file to compile in isolation during early development. These types are
 * now provided by velo/types.h; the block is kept as a historical reference
 * and must NOT be re-enabled.
 */
// (disabled on purpose, see the comment above)
// NOLINTNEXTLINE(readability-avoid-unconditional-preprocessor-if)
#if 0
typedef struct {
    const char* payload;
    size_t payload_len;
} velo_message_envelope_t;

typedef struct {
    velo_message_envelope_t** storage;
    size_t head;
    size_t tail;
    size_t mask;
} velo_task_mailbox_t;

struct velo_task_header {
    velo_task_error_t exception;
    velo_task_mailbox_t mailbox;
    int (*run_fn)(struct velo_task_header* self);
};
#endif

/**
 * @struct velo_json_task_t
 * @brief Concrete streaming JSON parser task.
 *
 * Inherits the scheduling infrastructure via the embedded @c header (which
 * must remain the first member for @c VELO_CONTAINER_OF pointer arithmetic).
 *
 * Its two coroutine stacks are not embedded here: the parser declares
 * them in its @c VELO_TASK_INFO storage spec (a `state` stack of @c uintptr_t
 * resume points and a `data` stack of @ref velo_json_stack_frame_t nesting
 * frames), and the runtime provisions them — growable, so deep nesting past the
 * initial @c VELO_CONFIG_JSON_MAX_DEPTH does not overflow, up to
 * @c VELO_CONFIG_JSON_DEPTH_LIMIT. The caller supplies no stack buffers; it
 * just zero-inits the task, sets @c run_fn, and (for a hand-driven task)
 * reclaims storage with @ref velo_task_storage_release. See
 * docs/task-storage-spec.md.
 */
typedef struct {
    /** Messaging task header (carries the mailbox) — must be first. */
    velo_messaging_task_header_t header;

    /** Byte offset into the current envelope's payload for incremental reads.
     */
    size_t current_env_offset;

    /** Running count of JSON keys parsed; used by tests for verification. */
    uint32_t verified_keys_count;
    /** Running count of JSON values parsed: every value but the root, scalar
     *  or container, object member or array element; used by tests. */
    uint32_t verified_values_count;

    /** Copy-out buffer for the current key/scalar token (diagnostics only); a
     *  token's bytes are copied here as it is scanned so no @ref
     *  velo_json_token_t ever aliases freed envelope memory. */
    char token_text[VELO_JSON_TOKEN_PREVIEW_MAX];

    /* -- Partial-token state, carried across yields and envelopes. -------- */

    /** The token in progress (@ref velo_json_scan_kind_t), or
     *  @c VELO_JSON_SCAN_NONE between tokens. */
    uint8_t scan_kind;
    /** String scan: the previous byte was an unconsumed backslash. */
    bool scan_in_escape;
    /** String scan: hex digits still owed by a @c \uXXXX escape (0..4). */
    uint8_t scan_hex_left;
    /** Primitive scan: the grammar state of the number or literal so far. */
    uint8_t scan_num;
    /** String scan: a high surrogate waiting for its low half (0 if none). */
    uint16_t scan_high;
    /** String scan: the code unit a @c \uXXXX escape has spelled so far. */
    uint32_t scan_code;
    /** String scan: input offset of the current escape's backslash. */
    size_t scan_escape_at;
    /** String scan: input offset of @c scan_high's escape. */
    size_t scan_high_at;
    /** A delimiter the primitive scanner read past and handed back; the next
     *  byte read returns it before touching the mailbox. */
    bool has_pushback;
    /** The handed-back delimiter (valid while @c has_pushback). */
    char pushback;
    /** Input bytes taken from the mailbox so far (a handed-back byte is
     *  counted once). */
    size_t input_offset;
    /** After a syntax error: the zero-based input offset it is reported at. */
    size_t error_offset;
    /** Bytes of the token in progress scanned so far (decoded, for a string)
     *  — its full length, which may exceed the truncated preview in
     *  @c token_text. */
    size_t scan_length;
    /** Opt-in (set before the first run): the document is complete only at
     *  the @ref VELO_JSON_MSG_END envelope. */
    bool await_end;
    /** Runtime-managed: the end mark was read. Callers must not set it. */
    bool input_ended;
    /** Runtime-managed: the root has closed. Callers must not set it. */
    bool root_closed;
} velo_json_task_t;

/**
 * @brief Main coroutine entry point for the JSON parser.
 *
 * Conforms to the @c run_fn signature expected by @ref velo_task_header.
 * Reads the next available envelope from the task mailbox, advances the parse
 * state machine, and returns:
 * - @ref VELO_TASK_STATUS_YIELD  — more input is needed; reschedule.
 * - @ref VELO_TASK_STATUS_SUCCESS — the complete JSON document was parsed.
 * - @ref VELO_TASK_STATUS_FAILURE — a syntax error was encountered; the
 *   exception frame (@c velo_task_exception) is populated with details.
 *
 * @param self Pointer to the base task header (concrete type is
 *             @ref velo_json_task_t, recoverable via @c VELO_CONTAINER_OF).
 * @return Execution status for the scheduler.
 */
velo_task_status_t velo_json_parser_run(struct velo_task_header *self);

#endif // VELO_JSON_H
