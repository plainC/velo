/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_json_parser.c
 * @brief Unit tests for the streaming coroutine JSON parser.
 *
 * Tests inject JSON fragments into the task mailbox in chunks, drive the
 * parser coroutine, and verify yield/completion status and parse counts.
 */

#include <stdlib.h>
#include <string.h>

#include "velo/formats/json.h"
#include "velo/mailbox.h"

/* Every finished token is recorded through the parser's test seam (see
 * VELO_JSON_TOKEN_HOOK in json.c), so a split parse can be compared token by
 * token — bytes, full length and kind — against the unsplit one. */
static void trace_record(velo_json_scan_kind_t kind,
                         const velo_json_task_t *task,
                         const velo_json_token_t *token);
#define VELO_JSON_TOKEN_HOOK(task, kind, token)                                \
    trace_record((kind), (task), (token))

#include "velo/lib/json.c"

/* The split parse being recorded by trace_record, or NULL (defined below). */
struct parse_result;
static struct parse_result *g_trace;

#include "unity.h"

/* ========================================================================== */
/* Helpers                                                                   */
/* ========================================================================== */

static void
inject_fragment(velo_json_task_t *task, const char *str)
{
    velo_message_envelope_t *env = malloc(sizeof(velo_message_envelope_t));
    TEST_ASSERT_NOT_NULL(env);
    strncpy(env->payload, str, VELO_CONFIG_PAYLOAD_MAX - 1);
    env->payload[VELO_CONFIG_PAYLOAD_MAX - 1] = '\0';
    env->payload_size = strlen(str);

    velo_task_mailbox_t *mbox = &task->header.mailbox;
    mbox->storage[mbox->tail & mbox->mask] = env;
    mbox->tail++;
}

/* ========================================================================== */
/* setUp / tearDown                                                           */
/* ========================================================================== */

#define MBOX_CAP 8

static velo_json_task_t g_task;

void
setUp(void)
{
    memset(&g_task, 0, sizeof(g_task));
    g_trace = NULL; /* a failed split parse may have left it dangling */
    g_task.header.base.run_fn = velo_json_parser_run;
    g_task.header.base.tier = VELO_TASK_TIER_MESSAGING;
    g_task.current_env_offset = 0;

    g_task.header.mailbox.head = 0;
    g_task.header.mailbox.tail = 0;
    g_task.header.mailbox.mask = MBOX_CAP - 1;
    g_task.header.mailbox.storage = (velo_message_envelope_t **)malloc(
        sizeof(velo_message_envelope_t *) * MBOX_CAP);
}

void
tearDown(void)
{
    velo_task_mailbox_drain(&g_task.header.mailbox);
    velo_task_mailbox_destroy(&g_task.header.mailbox);
    /* Reclaim the parser's runtime-provisioned stacks (hand-driven task, never
     * velo_task_destroy'd). NULL-safe if a test never ran the parser. */
    velo_task_storage_release(&g_task.header.base);
}

/* ========================================================================== */
/* Initialization state                                                      */
/* ========================================================================== */

void
test_run_fn_is_set(void)
{
    TEST_ASSERT_NOT_NULL(g_task.header.base.run_fn);
}

void
test_mailbox_storage_initialized(void)
{
    TEST_ASSERT_NOT_NULL(g_task.header.mailbox.storage);
}

/* ========================================================================== */
/* Streaming parse — per-chunk yield behaviour                               */
/* ========================================================================== */

void
test_first_chunk_yields(void)
{
    inject_fragment(&g_task, "{ \"a\": 1, \"b\": false, ");
    velo_task_status_t s = g_task.header.base.run_fn(&g_task.header.base);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_YIELD, s);
}

void
test_second_chunk_yields(void)
{
    inject_fragment(&g_task, "{ \"a\": 1, \"b\": false, ");
    g_task.header.base.run_fn(&g_task.header.base); /* consume chunk 1 */

    inject_fragment(&g_task, "\"c\": {\"foo\": \"goo\", \"x\": 3.3}, ");
    velo_task_status_t s = g_task.header.base.run_fn(&g_task.header.base);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_YIELD, s);
}

/* ========================================================================== */
/* Streaming parse — full document completion                                */
/* ========================================================================== */

void
test_full_document_parse_succeeds(void)
{
    inject_fragment(&g_task, "{ \"a\": 1, \"b\": false, ");
    g_task.header.base.run_fn(&g_task.header.base);

    inject_fragment(&g_task, "\"c\": {\"foo\": \"goo\", \"x\": 3.3}, ");
    g_task.header.base.run_fn(&g_task.header.base);

    inject_fragment(&g_task, "\"m\": [1, 2, 3]}");
    velo_task_status_t s = g_task.header.base.run_fn(&g_task.header.base);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, s);
}

void
test_full_document_key_count(void)
{
    inject_fragment(&g_task, "{ \"a\": 1, \"b\": false, ");
    g_task.header.base.run_fn(&g_task.header.base);
    inject_fragment(&g_task, "\"c\": {\"foo\": \"goo\", \"x\": 3.3}, ");
    g_task.header.base.run_fn(&g_task.header.base);
    inject_fragment(&g_task, "\"m\": [1, 2, 3]}");
    g_task.header.base.run_fn(&g_task.header.base);

    /* Keys: "a", "b", "c", "foo", "x", "m" */
    TEST_ASSERT_EQUAL_INT(6, g_task.verified_keys_count);
}

void
test_full_document_value_count(void)
{
    inject_fragment(&g_task, "{ \"a\": 1, \"b\": false, ");
    g_task.header.base.run_fn(&g_task.header.base);
    inject_fragment(&g_task, "\"c\": {\"foo\": \"goo\", \"x\": 3.3}, ");
    g_task.header.base.run_fn(&g_task.header.base);
    inject_fragment(&g_task, "\"m\": [1, 2, 3]}");
    g_task.header.base.run_fn(&g_task.header.base);

    TEST_ASSERT_GREATER_OR_EQUAL_INT(5, g_task.verified_values_count);
}

/* ========================================================================== */
/* Single-chunk completion                                                    */
/* ========================================================================== */

void
test_empty_object_succeeds(void)
{
    inject_fragment(&g_task, "{}");
    velo_task_status_t s = g_task.header.base.run_fn(&g_task.header.base);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, s);
}

void
test_single_chunk_complete_parse_succeeds(void)
{
    inject_fragment(&g_task, "{\"ok\":1}");
    velo_task_status_t s = g_task.header.base.run_fn(&g_task.header.base);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, s);
}

/* Regression: a key string split across two queued envelopes. consume_string
 * crosses the envelope boundary in one run — the first envelope is popped and
 * freed mid-scan — which is exactly where the old zero-copy token aliased freed
 * memory. The token is now copied out, so the parse completes cleanly. */
void
test_string_spanning_envelopes_parses(void)
{
    inject_fragment(&g_task, "{ \"ab");
    inject_fragment(&g_task, "cd\": 1 }");
    velo_task_status_t s = g_task.header.base.run_fn(&g_task.header.base);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, s);
    TEST_ASSERT_EQUAL_INT(1, g_task.verified_keys_count);
}

/* ========================================================================== */
/* Syntax error detection                                                     */
/* ========================================================================== */

void
test_missing_opening_brace_fails(void)
{
    inject_fragment(&g_task, "\"not an object\"");
    velo_task_status_t s = g_task.header.base.run_fn(&g_task.header.base);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, s);
}

void
test_invalid_key_syntax_fails(void)
{
    /* Numeric literal where a quoted key is expected. */
    inject_fragment(&g_task, "{ 123: \"value\" }");
    velo_task_status_t s = g_task.header.base.run_fn(&g_task.header.base);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, s);
}

void
test_missing_colon_fails(void)
{
    /* Second quoted token instead of ':' triggers a colon-state failure. */
    inject_fragment(&g_task, "{ \"key\" \"value\" }");
    velo_task_status_t s = g_task.header.base.run_fn(&g_task.header.base);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, s);
}

void
test_deep_nesting_grows_past_initial_depth(void)
{
    /* Nest deeper than the initial VELO_CONFIG_JSON_MAX_DEPTH: the data/state
     * stacks grow from the task arena instead of overflowing (storage spec P2).
     * Before P2 this would have raised VELO_ERROR_STACK_OVERFLOW. */
    const int depth = VELO_CONFIG_JSON_MAX_DEPTH + 2; /* past the initial cap */
    char doc[VELO_CONFIG_PAYLOAD_MAX];
    size_t n = 0;
    for (int i = 0; i < depth; i++) {
        n += (size_t)snprintf(doc + n, sizeof(doc) - n, "{\"k\":");
    }
    doc[n++] = '1';
    for (int i = 0; i < depth; i++) {
        doc[n++] = '}';
    }
    doc[n] = '\0';
    TEST_ASSERT_TRUE(n < VELO_CONFIG_PAYLOAD_MAX); /* fits one envelope */

    inject_fragment(&g_task, doc);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS,
                          g_task.header.base.run_fn(&g_task.header.base));
}

/* ========================================================================== */
/* Token resumability (gitea #142): a token may span any envelope or yield    */
/* ========================================================================== */

#define TRACE_MAX 32
/* Power of two, and at least two envelopes per document byte. */
#define SPLIT_MBOX_CAP 512

typedef struct {
    int kind;
    size_t scan_length;
    char preview[VELO_JSON_TOKEN_PREVIEW_MAX];
} trace_entry_t;

/* Everything a parse is judged by: its final status, its counters, and the
 * ordered list of tokens it finished. */
typedef struct parse_result {
    velo_task_status_t status;
    uint32_t keys;
    uint32_t values;
    size_t error_offset;
    size_t ntokens;
    trace_entry_t tokens[TRACE_MAX];
} parse_result_t;

static void
trace_record(velo_json_scan_kind_t kind, const velo_json_task_t *task,
             const velo_json_token_t *token)
{
    if (g_trace == NULL || g_trace->ntokens >= TRACE_MAX) {
        return;
    }
    trace_entry_t *e = &g_trace->tokens[g_trace->ntokens++];
    e->kind = (int)kind;
    e->scan_length = task->scan_length;
    memcpy(e->preview, token->ptr, token->length);
    e->preview[token->length] = '\0';
}

static velo_json_task_t g_split_task;
/* The split parses run in await_end mode (end declared after the last piece).
 */
static bool g_await_end;

static void
split_task_setup(void)
{
    memset(&g_split_task, 0, sizeof(g_split_task));
    g_split_task.header.base.run_fn = velo_json_parser_run;
    g_split_task.header.base.tier = VELO_TASK_TIER_MESSAGING;
    g_split_task.header.mailbox.mask = SPLIT_MBOX_CAP - 1;
    g_split_task.header.mailbox.storage = (velo_message_envelope_t **)malloc(
        sizeof(velo_message_envelope_t *) * SPLIT_MBOX_CAP);
    TEST_ASSERT_NOT_NULL(g_split_task.header.mailbox.storage);
    g_split_task.await_end = g_await_end;
}

static void
split_task_teardown(void)
{
    velo_task_mailbox_drain(&g_split_task.header.mailbox);
    velo_task_mailbox_destroy(&g_split_task.header.mailbox);
    velo_task_storage_release(&g_split_task.header.base);
}

/* Queues the end-of-input envelope. */
static void
split_inject_end(void)
{
    velo_message_envelope_t *env = malloc(sizeof(velo_message_envelope_t));
    TEST_ASSERT_NOT_NULL(env);
    env->message_type = VELO_JSON_MSG_END;
    env->payload_size = 0;
    velo_task_mailbox_t *mbox = &g_split_task.header.mailbox;
    TEST_ASSERT_TRUE(mbox->tail - mbox->head < SPLIT_MBOX_CAP);
    mbox->storage[mbox->tail & mbox->mask] = env;
    mbox->tail++;
}

/* Queues bytes [from, to) of doc as one envelope (possibly empty). */
static void
split_inject(const char *doc, size_t from, size_t to)
{
    velo_message_envelope_t *env = malloc(sizeof(velo_message_envelope_t));
    TEST_ASSERT_NOT_NULL(env);
    TEST_ASSERT_TRUE(to - from <= VELO_CONFIG_PAYLOAD_MAX);
    memcpy(env->payload, doc + from, to - from);
    env->message_type = 0;
    env->payload_size = to - from;
    velo_task_mailbox_t *mbox = &g_split_task.header.mailbox;
    TEST_ASSERT_TRUE(mbox->tail - mbox->head < SPLIT_MBOX_CAP);
    mbox->storage[mbox->tail & mbox->mask] = env;
    mbox->tail++;
}

static bool
status_is_terminal(velo_task_status_t s)
{
    return s == VELO_TASK_STATUS_SUCCESS || s == VELO_TASK_STATUS_FAILURE;
}

/*
 * Parses doc split at the ascending cut offsets cuts[0..ncuts). Each piece
 * between cuts is one envelope; an empty envelope is also queued at every cut
 * when empty_at_cuts. A cut whose bit is set in yield_mask is a YIELD point:
 * everything before it is delivered and the parser run until the mailbox is
 * dry (it must YIELD, or have already finished), before anything after it is
 * delivered. Cuts without the bit are envelope boundaries crossed within one
 * run. ncuts == 0 is the unsplit reference parse.
 */
static void
parse_split(const char *doc, const size_t *cuts, size_t ncuts,
            const bool *yield_at, bool empty_at_cuts, parse_result_t *out)
{
    size_t len = strlen(doc);
    memset(out, 0, sizeof(*out));
    out->status = VELO_TASK_STATUS_YIELD;
    split_task_setup();
    g_trace = out;

    size_t from = 0;
    for (size_t i = 0; i <= ncuts && !status_is_terminal(out->status); i++) {
        size_t to = i < ncuts ? cuts[i] : len;
        split_inject(doc, from, to);
        if (i < ncuts && empty_at_cuts) {
            split_inject(doc, to, to);
        }
        from = to;
        if (i == ncuts && g_await_end) {
            split_inject_end();
        }
        if (i == ncuts || yield_at[i]) {
            out->status =
                g_split_task.header.base.run_fn(&g_split_task.header.base);
        }
    }
    /* A complete document either finished or failed; a trailing YIELD would
     * mean the parser lost bytes and is waiting for input that never comes. */
    TEST_ASSERT_TRUE(status_is_terminal(out->status));

    g_trace = NULL;
    out->keys = g_split_task.verified_keys_count;
    out->values = g_split_task.verified_values_count;
    out->error_offset = g_split_task.error_offset;
    split_task_teardown();
}

static void
assert_same_parse(const parse_result_t *want, const parse_result_t *got,
                  const char *what)
{
    TEST_ASSERT_EQUAL_INT_MESSAGE(want->status, got->status, what);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(want->keys, got->keys, what);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(want->values, got->values, what);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(want->error_offset, got->error_offset,
                                     what);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(want->ntokens, got->ntokens, what);
    for (size_t i = 0; i < want->ntokens; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(want->tokens[i].kind, got->tokens[i].kind,
                                      what);
        TEST_ASSERT_EQUAL_size_t_MESSAGE(want->tokens[i].scan_length,
                                         got->tokens[i].scan_length, what);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(want->tokens[i].preview,
                                         got->tokens[i].preview, what);
    }
}

static size_t g_split_parses; /* split parses compared, across all docs */

/* Bytes delivered after the parse ended (the root closed) are never read, so a
 * yield point after the root's closing byte is not a split that can agree: a
 * row with trailing bytes sets this to the root's last index. */
static size_t g_yield_limit = SIZE_MAX;

/*
 * Parses doc every way below and asserts each equals the unsplit parse:
 *   - every 2-way split, crossed as an envelope boundary in one run;
 *   - every 2-way split, with a yield (empty mailbox) at the cut;
 *   - every 2-way split, with an extra EMPTY envelope at the cut;
 *   - every 3-way split, a yield at the first cut and an envelope boundary at
 *     the second (a token can span both in one scan);
 *   - one byte per envelope, all queued for one run;
 *   - one byte per envelope, a yield after every byte.
 * Returns the unsplit result for the caller's absolute checks.
 */
static void
assert_every_split_agrees(const char *doc, parse_result_t *ref)
{
    static size_t cuts[VELO_CONFIG_PAYLOAD_MAX];
    static bool yields[VELO_CONFIG_PAYLOAD_MAX];
    static parse_result_t got;
    char what[96];
    size_t len = strlen(doc);
    TEST_ASSERT_TRUE(len < VELO_CONFIG_PAYLOAD_MAX); /* reference: 1 envelope */

    parse_split(doc, NULL, 0, NULL, false, ref);

    for (size_t k = 1; k < len; k++) {
        cuts[0] = k;
        yields[0] = false;
        snprintf(what, sizeof(what), "2-way envelope split at %zu", k);
        parse_split(doc, cuts, 1, yields, false, &got);
        assert_same_parse(ref, &got, what);
        snprintf(what, sizeof(what), "2-way empty-envelope split at %zu", k);
        parse_split(doc, cuts, 1, yields, true, &got);
        assert_same_parse(ref, &got, what);
        g_split_parses += 2;
        if (k > g_yield_limit) {
            continue;
        }
        yields[0] = true;
        snprintf(what, sizeof(what), "2-way yield split at %zu", k);
        parse_split(doc, cuts, 1, yields, false, &got);
        assert_same_parse(ref, &got, what);
        g_split_parses++;
    }

    for (size_t i = 1; i < len; i++) {
        if (i > g_yield_limit) {
            break;
        }
        for (size_t j = i + 1; j < len; j++) {
            cuts[0] = i;
            cuts[1] = j;
            yields[0] = true;
            yields[1] = false;
            snprintf(what, sizeof(what), "3-way split yield@%zu env@%zu", i, j);
            parse_split(doc, cuts, 2, yields, false, &got);
            assert_same_parse(ref, &got, what);
            g_split_parses++;
        }
    }

    for (size_t k = 1; k < len; k++) {
        cuts[k - 1] = k;
        yields[k - 1] = false;
    }
    parse_split(doc, cuts, len - 1, yields, false, &got);
    assert_same_parse(ref, &got, "one byte per envelope, one run");
    for (size_t k = 0; k + 1 < len; k++) {
        yields[k] = k + 1 <= g_yield_limit;
    }
    parse_split(doc, cuts, len - 1, yields, false, &got);
    assert_same_parse(ref, &got, "one byte per envelope, yield after each");
    g_split_parses += 2;
}

static void
assert_token(const parse_result_t *r, size_t i, velo_json_scan_kind_t kind,
             const char *preview, size_t scan_length)
{
    TEST_ASSERT_TRUE(i < r->ntokens);
    TEST_ASSERT_EQUAL_INT(kind, r->tokens[i].kind);
    TEST_ASSERT_EQUAL_STRING(preview, r->tokens[i].preview);
    TEST_ASSERT_EQUAL_size_t(scan_length, r->tokens[i].scan_length);
}

#define S VELO_JSON_SCAN_STRING
#define P VELO_JSON_SCAN_PRIMITIVE

/* Strings: escapes (a quote and a backslash that must NOT end the string), a
 * \u escape, a \u surrogate pair, and delimiters inside a string value, all
 * decoded (the pair to U+1F600's four UTF-8 bytes). */
void
test_split_strings_with_escapes(void)
{
    static const char doc[] =
        "{\"k\\\"e\\\\y\":\"v\\u00e4\\ud83d\\ude00\\n\\/\","
        "\"\\t\":\"a b,c:d}e]\"}";
    parse_result_t ref;
    assert_every_split_agrees(doc, &ref);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, ref.status);
    TEST_ASSERT_EQUAL_UINT32(2, ref.keys);
    TEST_ASSERT_EQUAL_UINT32(2, ref.values);
    TEST_ASSERT_EQUAL_size_t(4, ref.ntokens);
    assert_token(&ref, 0, S, "k\"e\\y", 5);
    assert_token(&ref, 1, S, "v\xc3\xa4\xf0\x9f\x98\x80\n/", 9);
    assert_token(&ref, 2, S, "\t", 1);
    assert_token(&ref, 3, S, "a b,c:d}e]", 10);
}

/* Scalars: a negative int, floats with signed exponents, zero, and the three
 * literals. Each ends at a delimiter the scanner reads past and hands back. */
void
test_split_numbers_and_literals(void)
{
    static const char doc[] = "{\"i\":-12,\"f\":-3.25e+10,\"g\":6.02E-23,"
                              "\"z\":0,\"t\":true,\"fa\":false,\"n\":null}";
    parse_result_t ref;
    assert_every_split_agrees(doc, &ref);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, ref.status);
    TEST_ASSERT_EQUAL_UINT32(7, ref.keys);
    TEST_ASSERT_EQUAL_UINT32(7, ref.values);
    TEST_ASSERT_EQUAL_size_t(14, ref.ntokens);
    assert_token(&ref, 1, P, "-12", 3);
    assert_token(&ref, 3, P, "-3.25e+10", 9);
    assert_token(&ref, 5, P, "6.02E-23", 8);
    assert_token(&ref, 7, P, "0", 1);
    assert_token(&ref, 9, P, "true", 4);
    assert_token(&ref, 11, P, "false", 5);
    assert_token(&ref, 12, S, "n", 1);
    assert_token(&ref, 13, P, "null", 4);
}

/* Nested containers, array elements of every scalar kind, and whitespace of
 * every kind between tokens (a primitive ends at whitespace, too). */
void
test_split_nested_containers(void)
{
    static const char doc[] =
        "{ \"o\" : { \"a\" : [ 1 , 2.5e3 , \"s\\\"t\" , null , true , false ] ,"
        " \"b\" : { } } ,\n\t\"z\" :\r 7 }";
    parse_result_t ref;
    assert_every_split_agrees(doc, &ref);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, ref.status);
    TEST_ASSERT_EQUAL_UINT32(4, ref.keys);
    /* Every non-root value: o, a, its six elements, b and z's 7. */
    TEST_ASSERT_EQUAL_UINT32(10, ref.values);
    TEST_ASSERT_EQUAL_size_t(11, ref.ntokens);
    assert_token(&ref, 0, S, "o", 1);
    assert_token(&ref, 1, S, "a", 1);
    assert_token(&ref, 2, P, "1", 1);
    assert_token(&ref, 3, P, "2.5e3", 5);
    assert_token(&ref, 4, S, "s\"t", 3);
    assert_token(&ref, 5, P, "null", 4);
    assert_token(&ref, 6, P, "true", 4);
    assert_token(&ref, 7, P, "false", 5);
    assert_token(&ref, 8, S, "b", 1);
    assert_token(&ref, 9, S, "z", 1);
    assert_token(&ref, 10, P, "7", 1);
}

/* Objects and arrays as array elements, at several depths, empty and not, and
 * a container after a container in the same array. */
void
test_split_containers_inside_arrays(void)
{
    static const char doc[] =
        "{\"a\":[{\"b\":1},[2,[3,{\"c\":[]}]],{}],\"d\":[[[]]]}";
    parse_result_t ref;
    assert_every_split_agrees(doc, &ref);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, ref.status);
    TEST_ASSERT_EQUAL_UINT32(4, ref.keys);
    TEST_ASSERT_EQUAL_UINT32(13, ref.values);
    TEST_ASSERT_EQUAL_size_t(7, ref.ntokens);
    assert_token(&ref, 0, S, "a", 1);
    assert_token(&ref, 1, S, "b", 1);
    assert_token(&ref, 2, P, "1", 1);
    assert_token(&ref, 3, P, "2", 1);
    assert_token(&ref, 4, P, "3", 1);
    assert_token(&ref, 5, S, "c", 1);
    assert_token(&ref, 6, S, "d", 1);
}

/* An array is a valid root, and its elements may be containers too. */
void
test_split_root_array(void)
{
    static const char doc[] = "[{\"x\":[1,2]},[[\"y\"]],3,\"s\"]";
    parse_result_t ref;
    assert_every_split_agrees(doc, &ref);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, ref.status);
    TEST_ASSERT_EQUAL_UINT32(1, ref.keys);
    TEST_ASSERT_EQUAL_UINT32(9, ref.values);
    TEST_ASSERT_EQUAL_size_t(6, ref.ntokens);
    assert_token(&ref, 0, S, "x", 1);
    assert_token(&ref, 3, S, "y", 1);
    assert_token(&ref, 5, S, "s", 1);
}

/* Arrays and objects alternate past the initial stack depth: both stacks grow
 * while the steps of every enclosing container are kept. The document spans
 * several envelopes, each a yield point. */
void
test_deep_array_object_nesting(void)
{
    enum { DOC_MAX = 1024, CHUNK = 100 };
    const int depth = VELO_CONFIG_JSON_MAX_DEPTH + 2;
    static char doc[DOC_MAX];
    static size_t cuts[DOC_MAX / CHUNK];
    static bool yields[DOC_MAX / CHUNK];
    size_t n = 0;
    doc[n++] = '{';
    for (int i = 0; i < depth; i++) {
        n += (size_t)snprintf(doc + n, DOC_MAX - n, "\"k\":[0,{");
    }
    for (int i = 0; i < depth; i++) {
        n += (size_t)snprintf(doc + n, DOC_MAX - n, "},1]");
    }
    n += (size_t)snprintf(doc + n, DOC_MAX - n, ",\"z\":2}");
    TEST_ASSERT_TRUE(n < DOC_MAX);

    size_t ncuts = 0;
    for (size_t at = CHUNK; at < n; at += CHUNK) {
        cuts[ncuts] = at;
        yields[ncuts++] = true;
    }
    parse_result_t r;
    parse_split(doc, cuts, ncuts, yields, false, &r);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, r.status);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)depth + 1, r.keys);
    /* Per level: the array, its 0, its object and its 1; then z's 2. */
    TEST_ASSERT_EQUAL_UINT32((uint32_t)depth * 4 + 1, r.values);
}

/* Row F7: VELO_CONFIG_JSON_DEPTH_LIMIT open containers parse, one more fails
 * at its bracket, so a stream of '[' cannot grow the stacks without bound.
 * The document spans many envelopes, each a yield point. */
static void
parse_nested_arrays(int depth, parse_result_t *r)
{
    enum { CHUNK = 100 };
    static char doc[2 * VELO_CONFIG_JSON_DEPTH_LIMIT + 8];
    static size_t cuts[sizeof doc / CHUNK + 1];
    static bool yields[sizeof doc / CHUNK + 1];
    size_t n = 0;
    for (int i = 0; i < depth; i++) {
        doc[n++] = '[';
    }
    for (int i = 0; i < depth; i++) {
        doc[n++] = ']';
    }
    doc[n] = '\0';
    size_t ncuts = 0;
    for (size_t at = CHUNK; at < n; at += CHUNK) {
        cuts[ncuts] = at;
        yields[ncuts++] = true;
    }
    parse_split(doc, cuts, ncuts, yields, false, r);
}

void
test_nesting_at_the_depth_limit(void)
{
    parse_result_t r;
    parse_nested_arrays(VELO_CONFIG_JSON_DEPTH_LIMIT, &r);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, r.status);
    parse_nested_arrays(VELO_CONFIG_JSON_DEPTH_LIMIT + 1, &r);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, r.status);
    TEST_ASSERT_EQUAL_size_t(VELO_CONFIG_JSON_DEPTH_LIMIT, r.error_offset);
}

/* Tokens longer than the preview: the preview truncates, but the full length
 * is still counted — so a byte lost at any split shows up as a short count. */
void
test_split_tokens_longer_than_preview(void)
{
    static const char doc[] =
        "{\"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_"
        "!abcd\":1234567890123456789012345678901234567890123456789}";
    parse_result_t ref;
    assert_every_split_agrees(doc, &ref);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, ref.status);
    TEST_ASSERT_EQUAL_size_t(2, ref.ntokens);
    assert_token(
        &ref, 0, S,
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-", 69);
    assert_token(&ref, 1, P,
                 "1234567890123456789012345678901234567890123456789", 49);
}

/* A malformed escape fails the same way wherever the input is split — the
 * escape state survives a split between the backslash and what follows it,
 * and inside a \u escape's hex digits. */
void
test_split_invalid_escapes_fail(void)
{
    static const struct {
        const char *doc;
        size_t at;
    } rows[] = {
        {"{\"a\\x\":1}", 4},
        {"{\"a\":\"\\u12G4\"}", 10},
        {"{\"a\":\"\\u12\"}", 10},
    };
    for (size_t d = 0; d < sizeof(rows) / sizeof(rows[0]); d++) {
        parse_result_t ref;
        assert_every_split_agrees(rows[d].doc, &ref);
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_TASK_STATUS_FAILURE, ref.status,
                                      rows[d].doc);
        TEST_ASSERT_EQUAL_size_t_MESSAGE(rows[d].at, ref.error_offset,
                                         rows[d].doc);
    }
}

/* Every escape decodes, and \u escapes become UTF-8 at each length: 1, 2 and
 * 3 bytes, the edges of the surrogate range, and pairs at both ends of the
 * supplementary planes (U+10000, U+10FFFF), with upper- and lower-case hex. */
void
test_split_unicode_escapes_decode(void)
{
    static const char doc[] =
        "{\"\\u0041\\u00e9\\u20AC\\uD7FF\\uE000\":"
        "[\"\\uD800\\uDC00\",\"\\udbff\\udfff\",\"\\b\\f\\r\"]}";
    parse_result_t ref;
    assert_every_split_agrees(doc, &ref);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, ref.status);
    TEST_ASSERT_EQUAL_size_t(4, ref.ntokens);
    assert_token(&ref, 0, S, "A\xc3\xa9\xe2\x82\xac\xed\x9f\xbf\xee\x80\x80",
                 12);
    assert_token(&ref, 1, S, "\xf0\x90\x80\x80", 4);
    assert_token(&ref, 2, S, "\xf4\x8f\xbf\xbf", 4);
    assert_token(&ref, 3, S, "\b\f\r", 3);
}

/* An unpaired surrogate fails at the backslash of the escape that cannot be
 * paired, wherever the input is split: a lone high or low half, a reversed
 * pair, a high half followed by a plain byte, another escape, the closing
 * quote or a second high half. */
void
test_split_unpaired_surrogates_fail(void)
{
    static const struct {
        const char *doc;
        size_t at;
    } rows[] = {
        {"{\"a\":\"\\ud83d\"}", 6},
        {"{\"a\":\"\\ude00\"}", 6},
        {"{\"a\":\"\\ude00\\ud83d\"}", 6},
        {"{\"a\":\"x\\ud83dy\\ude00\"}", 7},
        {"{\"a\":\"\\ud83d\\n\"}", 6},
        {"{\"a\":\"\\ud83d\\ud83d\\ude00\"}", 6},
        {"{\"a\":\"\\ud83d\\u0041\"}", 6},
        {"{\"\\udfff\":1}", 2},
        {"[\"ok\",\"\\uDBFF\"]", 7},
    };
    for (size_t d = 0; d < sizeof(rows) / sizeof(rows[0]); d++) {
        parse_result_t ref;
        assert_every_split_agrees(rows[d].doc, &ref);
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_TASK_STATUS_FAILURE, ref.status,
                                      rows[d].doc);
        TEST_ASSERT_EQUAL_size_t_MESSAGE(rows[d].at, ref.error_offset,
                                         rows[d].doc);
    }
}

/* Separators are strict: a missing, leading, doubled or trailing comma, a
 * misplaced colon, a byte that cannot start a value and a mismatched closer
 * each fail at the offending byte, wherever the input is split. */
void
test_split_strict_separators_fail(void)
{
    static const struct {
        const char *doc;
        size_t at;
    } rows[] = {
        {"[1,]", 3},
        {"{\"a\":1,}", 7},
        {"[,]", 1},
        {"{,}", 1},
        {"[,1]", 1},
        {"{,\"a\":1}", 1},
        {"[1,,2]", 3},
        {"{\"a\":1,,\"b\":2}", 7},
        {"[1 2]", 3},
        {"{\"a\":1 \"b\":2}", 7},
        {"{\"a\":1\"b\":2}", 6},
        {"[1\"a\"]", 2},
        {"[\"a\"\"b\"]", 4},
        {"[true{}]", 5},
        {"[{}{}]", 3},
        {"[[][]]", 3},
        {"{\"a\":,}", 5},
        {"{\"a\":}", 5},
        {"{\"a\" 1}", 5},
        {"{\"a\"::1}", 5},
        {"[:]", 1},
        {"[1:2]", 2},
        {"[1}", 2},
        {"{\"a\":1]", 6},
        {"[[1],]", 5},
        {"[{},{},]", 7},
        {"{\"a\":{},}", 8},
        {"[1,2 , ]", 7},
        {"{\"a\":[1,]}", 8},
        {"{\"a\":[1],}", 9},
        {"{1:2}", 1},
        {"[}", 1},
        {"{]", 1},
        {",", 0},
        {"1", 0},
    };
    for (size_t d = 0; d < sizeof(rows) / sizeof(rows[0]); d++) {
        parse_result_t ref;
        if (strlen(rows[d].doc) > 1) {
            assert_every_split_agrees(rows[d].doc, &ref);
        } else {
            parse_split(rows[d].doc, NULL, 0, NULL, false, &ref);
        }
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_TASK_STATUS_FAILURE, ref.status,
                                      rows[d].doc);
        TEST_ASSERT_EQUAL_size_t_MESSAGE(rows[d].at, ref.error_offset,
                                         rows[d].doc);
    }
}

typedef struct {
    const char *doc;
    size_t at;    /* expected error_offset */
    size_t limit; /* g_yield_limit for the row (SIZE_MAX: none) */
} fail_row_t;

static void
assert_rows_fail_at(const fail_row_t *rows, size_t n)
{
    for (size_t d = 0; d < n; d++) {
        parse_result_t ref;
        g_yield_limit = rows[d].limit;
        assert_every_split_agrees(rows[d].doc, &ref);
        g_yield_limit = SIZE_MAX;
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_TASK_STATUS_FAILURE, ref.status,
                                      rows[d].doc);
        TEST_ASSERT_EQUAL_size_t_MESSAGE(rows[d].at, ref.error_offset,
                                         rows[d].doc);
    }
}

#define NL SIZE_MAX

/* With await_end the verdict does not depend on delivery timing: the trailing
 * rows fail at the same offset and the whitespace rows succeed, at EVERY yield
 * split, including yields after the root. */
void
test_split_await_end_agrees_at_every_yield(void)
{
    static const fail_row_t rows[] = {
        {"{}x", 2, SIZE_MAX},         {"[]]", 2, SIZE_MAX},
        {"{} {}", 3, SIZE_MAX},       {"[1]2", 3, SIZE_MAX},
        {"[] \n\t\r x", 7, SIZE_MAX}, {"[true]null", 6, SIZE_MAX},
    };
    parse_result_t ref;
    g_await_end = true;
    assert_rows_fail_at(rows, sizeof(rows) / sizeof(rows[0]));
    assert_every_split_agrees("{} \n\t\r ", &ref);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, ref.status);
    assert_every_split_agrees("{\"a\":[1,2.5,\"x\"]}", &ref);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, ref.status);
    g_await_end = false;
}

/* Hand-driven: the root closes, the parser waits, a byte arriving after a
 * yield is refused; a clean end succeeds; a truncated document fails at the
 * end; without await_end the parser finishes at the root as before. */
void
test_await_end_protocol(void)
{
    g_await_end = true;
    split_task_setup();
    velo_task_header_t *h = &g_split_task.header.base;
    split_inject("{}", 0, 2);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_YIELD, h->run_fn(h));
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_YIELD, h->run_fn(h));
    split_inject(" x", 0, 2);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, h->run_fn(h));
    TEST_ASSERT_EQUAL_size_t(3, g_split_task.error_offset);
    split_task_teardown();

    split_task_setup();
    split_inject("{}", 0, 2);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_YIELD, h->run_fn(h));
    split_inject_end();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, h->run_fn(h));
    split_task_teardown();

    split_task_setup();
    split_inject("{\"a\":", 0, 5);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_YIELD, h->run_fn(h));
    split_inject_end();
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, h->run_fn(h));
    TEST_ASSERT_EQUAL_size_t(5, g_split_task.error_offset);
    split_task_teardown();

    g_await_end = false;
    split_task_setup();
    split_inject("{}", 0, 2);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, h->run_fn(h));
    split_task_teardown();
}

/* Only whitespace may follow the root; the first other byte already delivered
 * fails at its offset, wherever the input is split. */
void
test_split_trailing_bytes_fail(void)
{
    static const fail_row_t rows[] = {
        {"{}x", 2, 1},         {"[]]", 2, 1},        {"{} {}", 3, 1},
        {"[1]2", 3, 2},        {"[1] ,", 4, 2},      {"{\"a\":1}\"", 7, 6},
        {"[] \n\t\r x", 7, 1}, {"[true]null", 6, 5}, {"{}\001", 2, 1},
    };
    assert_rows_fail_at(rows, sizeof(rows) / sizeof(rows[0]));
}

void
test_split_trailing_whitespace_accepted(void)
{
    parse_result_t ref;
    g_yield_limit = 1;
    assert_every_split_agrees("{} \n\t\r ", &ref);
    g_yield_limit = SIZE_MAX;
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, ref.status);
}

/* JSON's number grammar: -? (0|[1-9][0-9]*) (.[0-9]+)? ([eE][+-]?[0-9]+)?. */
void
test_split_malformed_numbers_fail(void)
{
    static const fail_row_t rows[] = {
        {"[01]", 2, NL},  {"[-]", 2, NL},     {"[-01]", 3, NL},
        {"[1.]", 3, NL},  {"[1.e5]", 3, NL},  {"[1e]", 3, NL},
        {"[1e+]", 4, NL}, {"[1e5.5]", 4, NL}, {"[1.5.5]", 4, NL},
        {"[1-]", 2, NL},  {"[--1]", 2, NL},   {"[+1]", 1, NL},
        {"[.5]", 1, NL},  {"[1..2]", 3, NL},  {"[0x1]", 2, NL},
        {"[1a]", 2, NL},  {"[1,-]", 4, NL},   {"{\"a\":01}", 6, NL},
        {"[0e]", 3, NL},  {"[1E-]", 4, NL},   {"[00]", 2, NL},
        {"[-.5]", 2, NL}, {"[1e5e5]", 4, NL},
    };
    assert_rows_fail_at(rows, sizeof(rows) / sizeof(rows[0]));
}

/* A literal is exactly true, false or null. */
void
test_split_malformed_literals_fail(void)
{
    static const fail_row_t rows[] = {
        {"[tru]", 4, NL},   {"[truee]", 5, NL}, {"[True]", 1, NL},
        {"[nul]", 4, NL},   {"[nulL]", 4, NL},  {"[falsy]", 5, NL},
        {"[t]", 2, NL},     {"[nan]", 2, NL},   {"[truefalse]", 5, NL},
        {"[nullx]", 5, NL}, {"[fals]", 5, NL},  {"[true1]", 5, NL},
    };
    assert_rows_fail_at(rows, sizeof(rows) / sizeof(rows[0]));
}

/* A raw byte below 0x20 inside a string (key or value) is an error; DEL and
 * the escaped spellings are not. */
void
test_split_control_chars_in_strings_fail(void)
{
    static const fail_row_t rows[] = {
        {"[\"a\001b\"]", 3, NL}, {"[\"a\nb\"]", 3, NL}, {"{\"a\tb\":1}", 3, NL},
        {"[\"\037\"]", 2, NL},   {"[\"\r\"]", 2, NL},
    };
    assert_rows_fail_at(rows, sizeof(rows) / sizeof(rows[0]));
}

void
test_split_valid_numbers_literals_controls_accepted(void)
{
    static const char doc[] =
        "[0,-0,1,-1,10,1.5,-1.5,0.5,1e5,1E5,1e+5,1e-5,1.5e10,-0.0e-0,"
        "123456789,true,false,null,\"a\\nb\\u0001\177\",{\"k\\t\":-2.5E+3}]";
    parse_result_t ref;
    assert_every_split_agrees(doc, &ref);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, ref.status);
    TEST_ASSERT_EQUAL_UINT32(1, ref.keys);
    TEST_ASSERT_EQUAL_UINT32(21, ref.values);
}

#undef NL

/* The same separators in their valid places, with whitespace around each. */
void
test_split_separators_accepted(void)
{
    static const char doc[] =
        "[ 1 , [ ] , { } , { \"a\" : [ 2 ] , \"b\" : { \"c\" : 3 } } ]";
    parse_result_t ref;
    assert_every_split_agrees(doc, &ref);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, ref.status);
    TEST_ASSERT_EQUAL_UINT32(3, ref.keys);
    /* 1, [], {}, the object, [2], 2, the inner object, 3 */
    TEST_ASSERT_EQUAL_UINT32(8, ref.values);
}

/* The issue's own regression shapes, spelled out: a string and a primitive
 * each split across a yield, and a primitive split across two envelopes. */
void
test_string_split_across_yield_resumes(void)
{
    static const size_t cut[] = {5};
    static const bool yield[] = {true};
    parse_result_t r;
    parse_split("{\"abcd\":1}", cut, 1, yield, false, &r);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, r.status);
    assert_token(&r, 0, S, "abcd", 4);
}

void
test_primitive_split_across_yield_resumes(void)
{
    static const size_t cut[] = {8};
    static const bool yield[] = {true};
    parse_result_t r;
    parse_split("{\"a\":12345}", cut, 1, yield, false, &r);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, r.status);
    assert_token(&r, 1, P, "12345", 5);
}

void
test_primitive_split_across_envelopes_resumes(void)
{
    static const size_t cut[] = {8};
    static const bool yield[] = {false};
    parse_result_t r;
    parse_split("{\"a\":12345}", cut, 1, yield, false, &r);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, r.status);
    assert_token(&r, 1, P, "12345", 5);
}

#undef S
#undef P

/* Runs last: the split sweeps above really ran (a guard against a sweep that
 * silently compares nothing). */
void
test_split_sweeps_ran(void)
{
    TEST_ASSERT_GREATER_THAN_size_t(10000, g_split_parses);
    printf("json split parses compared: %zu\n", g_split_parses);
}

/* ========================================================================== */
/* Main                                                                       */
/* ========================================================================== */

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_run_fn_is_set);
    RUN_TEST(test_mailbox_storage_initialized);

    RUN_TEST(test_string_spanning_envelopes_parses);
    RUN_TEST(test_first_chunk_yields);
    RUN_TEST(test_second_chunk_yields);

    RUN_TEST(test_full_document_parse_succeeds);
    RUN_TEST(test_full_document_key_count);
    RUN_TEST(test_full_document_value_count);

    RUN_TEST(test_empty_object_succeeds);
    RUN_TEST(test_single_chunk_complete_parse_succeeds);

    RUN_TEST(test_missing_opening_brace_fails);
    RUN_TEST(test_invalid_key_syntax_fails);
    RUN_TEST(test_missing_colon_fails);

    RUN_TEST(test_deep_nesting_grows_past_initial_depth);

    RUN_TEST(test_string_split_across_yield_resumes);
    RUN_TEST(test_primitive_split_across_yield_resumes);
    RUN_TEST(test_primitive_split_across_envelopes_resumes);
    RUN_TEST(test_split_strings_with_escapes);
    RUN_TEST(test_split_numbers_and_literals);
    RUN_TEST(test_split_nested_containers);
    RUN_TEST(test_split_containers_inside_arrays);
    RUN_TEST(test_split_root_array);
    RUN_TEST(test_deep_array_object_nesting);
    RUN_TEST(test_nesting_at_the_depth_limit);
    RUN_TEST(test_split_tokens_longer_than_preview);
    RUN_TEST(test_split_invalid_escapes_fail);
    RUN_TEST(test_split_strict_separators_fail);
    RUN_TEST(test_split_unicode_escapes_decode);
    RUN_TEST(test_split_unpaired_surrogates_fail);
    RUN_TEST(test_split_separators_accepted);
    RUN_TEST(test_split_trailing_bytes_fail);
    RUN_TEST(test_split_trailing_whitespace_accepted);
    RUN_TEST(test_split_await_end_agrees_at_every_yield);
    RUN_TEST(test_await_end_protocol);
    RUN_TEST(test_split_malformed_numbers_fail);
    RUN_TEST(test_split_malformed_literals_fail);
    RUN_TEST(test_split_control_chars_in_strings_fail);
    RUN_TEST(test_split_valid_numbers_literals_controls_accepted);
    RUN_TEST(test_split_sweeps_ran);

    return UNITY_END();
}
