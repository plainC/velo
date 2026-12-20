/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file regex_oneshot.inc
 * @brief The one-call helpers that take a pattern as text
 *        (@ref velo_regex_search, @ref velo_regex_group,
 *        @ref velo_regex_search_span_from, ...) and the process-wide cache of
 *        compiled programs they share. Compiled through regex.c's translation
 *        unit: the capture search drives the Pike VM, which stays static
 *        there.
 *
 * Needs from the parent, before the include: <stdatomic.h> (atomic_flag),
 * <stdbool.h>, <stdint.h>, <stdlib.h> (malloc, free), <string.h> (memcmp,
 * memcpy, strlen), velo/core/thread.h (velo_spin_lock_wait), velo/macros.h
 * (VELO_THREAD_LOCAL), velo/formats/regex.h, and regex.c's buffer run:
 * rx_run_buffer, rx_run_t (rx_run_open, rx_run_advance), rx_bufs_t
 * (rx_bufs_alloc, rx_bufs_free), rx_row_slots, RX_STACK_NEED and
 * RX_CAPS_STACK_SLOTS; <stdlib.h> also for calloc.
 */
#ifndef VELO_REGEX_C_FRAGMENT
#error "include only from regex.c"
#endif

/* ========================================================================== */
/* The one-shot program cache                                                 */
/* ========================================================================== */

/* The one-call wrappers below take a pattern as text, and a program (a
 * compiled `Regex`, a loop over one pattern) calls them with the same pattern
 * again and again: compiling per call would dominate a short match. So they
 * share this process-wide cache of compiled programs, keyed by the
 * pattern's bytes and whether it is the `.*(?:...)` search wrapping.
 *
 * OWNERSHIP. The cache owns every program in it, for the life of the process
 * (the table is reachable from this static, so LSan stays quiet). A caller
 * holds a program between rx_cache_take and rx_cache_give only, and runs it
 * read-only: velo_regex_exec keeps every buffer on its own stack, so threads
 * share a program. An entry is evicted (least recently taken first) only while
 * no caller holds it. When every entry is held, the program taken is the
 * caller's own and rx_cache_give destroys it. A pattern that does not compile
 * is never cached. */
#define RX_CACHE_SLOTS 32

typedef struct {
    char *pattern;      /* the key's bytes, NUL-terminated; NULL: free slot */
    size_t len;         /* the key's length */
    velo_regex_t *prog; /* the compiled program */
    uint64_t used;      /* rx_cache_clock at the last take */
    uint32_t holders;   /* callers between take and give */
    bool wrapped;       /* the key is the search wrapping of @c pattern */
} rx_cache_slot_t;

static rx_cache_slot_t rx_cache[RX_CACHE_SLOTS];
static uint64_t rx_cache_clock;
static atomic_flag rx_cache_lock = ATOMIC_FLAG_INIT;

static void
rx_cache_acquire_lock(void)
{
    if (atomic_flag_test_and_set_explicit(&rx_cache_lock,
                                          memory_order_acquire)) {
        velo_spin_lock_wait(&rx_cache_lock);
    }
}

static void
rx_cache_release_lock(void)
{
    atomic_flag_clear_explicit(&rx_cache_lock, memory_order_release);
}

/* The program cached for the key, its holder count raised; NULL when none.
 * Under the lock. */
static const velo_regex_t *
rx_cache_find(const char *pattern, size_t len, bool wrapped)
{
    for (size_t i = 0; i < RX_CACHE_SLOTS; i++) {
        rx_cache_slot_t *e = &rx_cache[i];
        if (e->pattern != NULL && e->len == len && e->wrapped == wrapped &&
            memcmp(e->pattern, pattern, len) == 0) {
            e->holders++;
            e->used = ++rx_cache_clock;
            return e->prog;
        }
    }
    return NULL;
}

/* Instructions the search wrapping `.*(?:...)` adds: the `.` and the star's
 * split. */
#define RX_SEARCH_WRAP_COST 2

/* The program cap a take under @p max_program judges by: the search
 * wrapping's instructions are not counted against the pattern. */
static int64_t
rx_cache_cap(int64_t max_program, bool wrapped)
{
    return (int64_t)rx_max_program(max_program) +
           (wrapped ? RX_SEARCH_WRAP_COST : 0);
}

/* Compile @p pattern (wrapped as `.*(?:pattern)` when @p wrapped) into a new
 * program of at most rx_cache_cap instructions; NULL when it does not compile
 * or memory runs out. */
static velo_regex_t *
rx_cache_compile(const char *pattern, size_t len, bool wrapped,
                 int64_t max_program)
{
    char *owned = NULL;
    const char *pat = pattern;
    size_t plen = len;
    if (wrapped) {
        owned = malloc(len + 7); /* ".*(?:" (5) + pat + ")" (1) + NUL (1) */
        if (owned == NULL) {
            return NULL;
        }
        memcpy(owned, ".*(?:", 5);
        memcpy(owned + 5, pattern, len);
        owned[5 + len] = ')';
        owned[6 + len] = '\0';
        pat = owned;
        plen = len + 6;
    }
    velo_regex_t *prog = NULL;
    velo_error_code_t ce = velo_regex_compile_limited(
        pat, plen, 0, rx_cache_cap(max_program, wrapped), &prog);
    free(owned);
    return ce == VELO_SUCCESS ? prog : NULL;
}

static void rx_cache_give(const velo_regex_t *prog);

/* The compiled program for @p pattern (its search wrapping when @p wrapped),
 * held until rx_cache_give; NULL when it does not compile within
 * @p max_program instructions (0: the configured default). A cached program
 * compiled under a larger cap is refused the same way. */
static const velo_regex_t *
rx_cache_take(const char *pattern, bool wrapped, int64_t max_program)
{
    size_t len = strlen(pattern);
    rx_cache_acquire_lock();
    const velo_regex_t *hit = rx_cache_find(pattern, len, wrapped);
    rx_cache_release_lock();
    if (hit != NULL) {
        if ((int64_t)hit->size > rx_cache_cap(max_program, wrapped)) {
            rx_cache_give(hit);
            return NULL;
        }
        return hit;
    }

    velo_regex_t *prog = rx_cache_compile(pattern, len, wrapped, max_program);
    char *key = prog != NULL ? malloc(len + 1) : NULL;
    if (key == NULL) {
        return prog; /* uncached: rx_cache_give destroys it */
    }
    memcpy(key, pattern, len + 1);

    rx_cache_slot_t *victim = NULL;
    rx_cache_acquire_lock();
    /* Another thread may have cached the key while this one compiled. */
    hit = rx_cache_find(pattern, len, wrapped);
    if (hit != NULL) {
        rx_cache_release_lock();
        free(key);
        velo_regex_destroy(prog);
        if ((int64_t)hit->size > rx_cache_cap(max_program, wrapped)) {
            rx_cache_give(hit);
            return NULL;
        }
        return hit;
    }
    for (size_t i = 0; i < RX_CACHE_SLOTS; i++) {
        rx_cache_slot_t *e = &rx_cache[i];
        if (e->holders == 0 &&
            (victim == NULL || e->pattern == NULL ||
             (victim->pattern != NULL && e->used < victim->used))) {
            victim = e;
        }
    }
    char *old_key = NULL;
    velo_regex_t *old_prog = NULL;
    if (victim != NULL) {
        old_key = victim->pattern;
        old_prog = victim->prog;
        *victim =
            (rx_cache_slot_t){key, len, prog, ++rx_cache_clock, 1, wrapped};
    }
    rx_cache_release_lock();
    free(old_key);
    velo_regex_destroy(old_prog);
    if (victim == NULL) {
        free(key); /* every slot held: the program stays the caller's */
    }
    return prog;
}

/* Ends the hold rx_cache_take gave on @p prog (NULL-safe). */
static void
rx_cache_give(const velo_regex_t *prog)
{
    if (prog == NULL) {
        return;
    }
    bool cached = false;
    rx_cache_acquire_lock();
    for (size_t i = 0; i < RX_CACHE_SLOTS; i++) {
        if (rx_cache[i].pattern != NULL && rx_cache[i].prog == prog) {
            rx_cache[i].holders--;
            cached = true;
            break;
        }
    }
    rx_cache_release_lock();
    if (!cached) {
        velo_regex_destroy((velo_regex_t *)prog);
    }
}

/* ========================================================================== */
/* One-call boolean wrappers (for the `regex` standard-library module) */
/* ========================================================================== */

/* What a wrapper asks of the anchored exec. */
typedef enum {
    RX_WRAP_SEARCH, /**< a match at ANY offset (re.search). */
    RX_WRAP_MATCH,  /**< a match at offset 0 (re.match).    */
    RX_WRAP_FULL    /**< a match at 0 spanning all of text (re.fullmatch). */
} rx_wrap_mode_t;

/* Compile @p pattern, run it over @p text per @p mode, free, return the bool.
 * exec is anchored at the start, so MATCH takes the prefix result and FULL
 * additionally requires the match to span the whole subject.
 *
 * SEARCH (match at ANY offset) does NOT loop the offset: restarting the
 * anchored engine on each `text + i` as a fresh buffer would lose left context
 * — `^` matches at position 0 of every slice (so `^\d` would "search"-match
 * anywhere) and `\b`/`\B` reset `prev_byte` at each offset (false boundaries).
 * Instead the pattern is prefixed with a non-capturing `.*(?: … )`, so ONE
 * anchored run over the whole subject scans every start position at once: `^`
 * then only fires when the `.*` consumed nothing (the true start) and `\b`
 * tracks `prev_byte` across the single pass. That is also the engine's
 * linear-time Thompson search rather than an O(n*m)-per-offset loop. (`.`
 * excludes only NUL, so the prefix walks past newlines; and a bool needs only
 * existence, for which the engine's greedy/lazy equivalence is immaterial.) A
 * pattern that fails to compile — the user's, or the wrapped one — is "no
 * match", not a fault. */
static bool
rx_wrap(const char *pattern, const char *text, rx_wrap_mode_t mode)
{
    if (pattern == NULL || text == NULL) {
        return false;
    }
    const velo_regex_t *prog =
        rx_cache_take(pattern, mode == RX_WRAP_SEARCH, 0);
    if (prog == NULL) {
        return false;
    }
    size_t tlen = strlen(text);
    velo_regex_match_t m;
    bool ok =
        velo_regex_exec(prog, text, tlen, &m) == VELO_SUCCESS && m.matched;
    if (ok && mode == RX_WRAP_FULL) {
        ok = m.length == tlen;
    }
    rx_cache_give(prog);
    return ok;
}

int64_t
velo_regex_search(const char *pattern, const char *text)
{
    return rx_wrap(pattern, text, RX_WRAP_SEARCH) ? 1 : 0;
}

int64_t
velo_regex_match(const char *pattern, const char *text)
{
    return rx_wrap(pattern, text, RX_WRAP_MATCH) ? 1 : 0;
}

int64_t
velo_regex_fullmatch(const char *pattern, const char *text)
{
    return rx_wrap(pattern, text, RX_WRAP_FULL) ? 1 : 0;
}

int64_t
velo_regex_group_count(const char *pattern)
{
    return velo_regex_group_count_limited(pattern, 0);
}

int64_t
velo_regex_group_count_limited(const char *pattern, int64_t max_program)
{
    if (pattern == NULL) {
        return 0;
    }
    const velo_regex_t *prog = rx_cache_take(pattern, false, max_program);
    if (prog == NULL) {
        return 0; /* a pattern that does not compile has no groups */
    }
    int64_t n =
        (int64_t)prog->ngroups - 1; /* exclude the whole-match group 0 */
    rx_cache_give(prog);
    return n < 0 ? 0 : n;
}

/* Copy capture group @p n out of @p submatch into a per-thread buffer and
 * return it (or "" when unmatched / out of range / non-participating). The
 * buffer is freed on the NEXT call on the same thread — the caller copies it
 * immediately, so it is thread-safe and needs no caller free. Shared
 * by the anchored (velo_regex_group) and search (velo_regex_search_group)
 * extractors. */
static const char *
rx_group_result(const char *text, const velo_regex_capture_t *submatch,
                bool matched, int64_t n)
{
    static VELO_THREAD_LOCAL char *tl_group = NULL;
    free(tl_group); /* release the previous call's result */
    tl_group = NULL;

    /* end < start was REACHABLE under the old shared capture set (`(a(b)?)+`
     * on "aba" gave group 2 = [3,2)), and `end - start` then wrapped to a
     * huge length: malloc(SIZE_MAX + 1) = malloc(0), then a SIZE_MAX memcpy.
     * Per-thread captures cannot produce it; refuse it anyway. */
    if (!matched || n < 0 || n >= VELO_CONFIG_REGEX_MAX_GROUPS ||
        !submatch[n].valid || submatch[n].end < submatch[n].start) {
        return "";
    }
    size_t start = submatch[n].start;
    size_t len = submatch[n].end - start;
    tl_group = malloc(len + 1);
    if (tl_group == NULL) {
        return "";
    }
    memcpy(tl_group, text + start, len);
    tl_group[len] = '\0';
    return tl_group;
}

/* Leftmost UNANCHORED search with captures: try an anchored match at each start
 * offset (over the suffix `text + start`, seeded so `^` fires only at the true
 * start and `\b` sees the real preceding byte, and so offsets come out
 * absolute) and take the FIRST that hits. The POSIX (leftmost-longest) engine's
 * `.*`-prefixed single-pass search reports the WRONG occurrence's captures, so
 * a search-with-captures scans instead — O(n·m), but correct. */
static bool
rx_search_leftmost_from(const velo_regex_t *prog, const char *text, size_t len,
                        size_t from, velo_regex_capture_t *submatch)
{
    for (size_t start = from; start <= len; start++) {
        bool matched = false;
        size_t end = 0;
        int token = 0;
        int seed = start > 0 ? (int)(unsigned char)text[start - 1] : -1;
        if (rx_run_buffer(prog->code, prog->size, prog->icase, prog->ngroups,
                          text + start, len - start, submatch, &matched, &end,
                          &token, start, seed, NULL, false) != VELO_SUCCESS) {
            return false;
        }
        if (matched) {
            return true; /* the leftmost start that matches */
        }
    }
    return false;
}

static bool
rx_search_leftmost(const velo_regex_t *prog, const char *text, size_t len,
                   velo_regex_capture_t *submatch)
{
    return rx_search_leftmost_from(prog, text, len, 0, submatch);
}

const char *
velo_regex_group(const char *pattern, const char *text, int64_t n)
{
    /* ANCHORED capture extraction (like Python re.match(...).group(n)): the
     * pattern must match at the START of `text`. Group 0 is the whole match,
     * 1..N the parenthesised groups. */
    if (pattern == NULL || text == NULL) {
        return rx_group_result(NULL, NULL, false, n);
    }
    const velo_regex_t *prog = rx_cache_take(pattern, false, 0);
    if (prog == NULL) {
        return rx_group_result(NULL, NULL, false, n);
    }
    velo_regex_match_t m;
    bool matched =
        velo_regex_exec(prog, text, strlen(text), &m) == VELO_SUCCESS &&
        m.matched;
    const char *result = rx_group_result(text, m.submatch, matched, n);
    rx_cache_give(prog);
    return result;
}

const char *
velo_regex_search_group(const char *pattern, const char *text, int64_t n)
{
    /* UNANCHORED capture extraction (like Python re.search(...).group(n)): the
     * LEFTMOST match anywhere in `text`. Same "" contract as velo_regex_group.
     */
    if (pattern == NULL || text == NULL) {
        return rx_group_result(NULL, NULL, false, n);
    }
    const velo_regex_t *prog = rx_cache_take(pattern, false, 0);
    if (prog == NULL) {
        return rx_group_result(NULL, NULL, false, n);
    }
    velo_regex_capture_t submatch[VELO_CONFIG_REGEX_MAX_GROUPS];
    bool matched = rx_search_leftmost(prog, text, strlen(text), submatch);
    const char *result = rx_group_result(text, submatch, matched, n);
    rx_cache_give(prog);
    return result;
}

/* The leftmost match of @p pattern in @p text at or after byte @p from, its
 * captures in @p submatch; false when there is none, the pattern does not
 * compile, or @p from is outside the text. */
static bool
rx_search_captures_from(const char *pattern, const char *text, int64_t from,
                        velo_regex_capture_t *submatch, int *out_groups)
{
    if (pattern == NULL || text == NULL || from < 0) {
        return false;
    }
    size_t len = strlen(text);
    if ((uint64_t)from > len) {
        return false;
    }
    const velo_regex_t *prog = rx_cache_take(pattern, false, 0);
    if (prog == NULL) {
        return false;
    }
    bool matched =
        rx_search_leftmost_from(prog, text, len, (size_t)from, submatch);
    *out_groups = (int)prog->ngroups;
    rx_cache_give(prog);
    return matched;
}

int64_t
velo_regex_search_span_from(const char *pattern, const char *text, int64_t from,
                            int64_t n, int64_t *start, int64_t *end)
{
    /* Both outs are always written: (-1, -1) unless group n participated. */
    *start = -1;
    *end = -1;
    velo_regex_capture_t submatch[VELO_CONFIG_REGEX_MAX_GROUPS];
    int groups = 0;
    if (!rx_search_captures_from(pattern, text, from, submatch, &groups) ||
        n < 0 || n >= groups || !submatch[n].valid ||
        submatch[n].end < submatch[n].start) {
        return 0;
    }
    *start = (int64_t)submatch[n].start;
    *end = (int64_t)submatch[n].end;
    return 1;
}

/* Group g's [start, end) of @p submatch into @p spans[2g], @p spans[2g + 1],
 * (-1, -1) for a group that did not take part; the number of groups written
 * (at most @p cap / 2). */
static int64_t
rx_spans_write(const velo_regex_capture_t *submatch, int groups, int64_t *spans,
               size_t cap)
{
    int64_t written = 0;
    for (size_t g = 0; g < (size_t)groups && 2 * g + 1 < cap; g++) {
        bool took = submatch[g].valid && submatch[g].end >= submatch[g].start;
        spans[2 * g] = took ? (int64_t)submatch[g].start : -1;
        spans[2 * g + 1] = took ? (int64_t)submatch[g].end : -1;
        written = (int64_t)g + 1;
    }
    return written;
}

int64_t
velo_regex_search_spans_from(const char *pattern, const char *text,
                             int64_t from, int64_t *spans, size_t cap)
{
    velo_regex_capture_t submatch[VELO_CONFIG_REGEX_MAX_GROUPS];
    int groups = 0;
    if (spans == NULL ||
        !rx_search_captures_from(pattern, text, from, submatch, &groups)) {
        return 0;
    }
    return rx_spans_write(submatch, groups, spans, cap);
}

int64_t
velo_regex_search_span(const char *pattern, const char *text, int64_t n,
                       int64_t *start, int64_t *end)
{
    return velo_regex_search_span_from(pattern, text, 0, n, start, end);
}

/* ========================================================================== */
/* The budgeted run behind the `regex` module                                 */
/* ========================================================================== */

/* Which pass a run record is in. */
typedef enum {
    RX_PASS_ONE,     /* SEARCH, MATCH, FULL: one pass over the text */
    RX_PASS_WRAPPED, /* LEFTMOST: the `.*(?:...)` pass to the earliest end */
    RX_PASS_SCAN     /* LEFTMOST: the anchored pass at one start */
} rx_pass_t;

/* A match in progress (velo_regex_run_create): the programs it holds, its
 * budget, the pass it is in and that pass's state. A LEFTMOST search runs
 * one pass of the `.*(?:...)` wrapping from `from` first, stopped at its
 * first accept, so a text with no match costs one linear pass rather than a
 * scan of every start, and reads no further than the earliest end of a
 * match; the leftmost match starts at or before that end, so the start scan
 * that follows (from the same budget) tries no later start. */
struct velo_regex_run_rec {
    const velo_regex_t *prog;    /* held; SEARCH's is the wrapping */
    const velo_regex_t *wrapped; /* LEFTMOST's wrapping, held while it runs */
    const char *text;            /* borrowed */
    size_t len;
    velo_regex_run_mode_t mode;
    rx_pass_t pass;
    size_t start; /* SCAN: the start this pass tries */
    size_t last;  /* SCAN: the last start to try */
    int ngroups;  /* the program's groups, group 0 included */
    int64_t budget;
    bool done;
    velo_error_code_t rc; /* once done */
    bool matched;         /* once done with VELO_SUCCESS */
    velo_regex_capture_t submatch[VELO_CONFIG_REGEX_MAX_GROUPS];
    rx_bufs_t bufs;
    bool bufs_owned; /* bufs are heap, freed with the record */
    rx_run_t run;    /* the pass in progress */
};

static void
rx_record_end(velo_regex_run_t *r, velo_error_code_t rc, bool matched)
{
    r->done = true;
    r->rc = rc;
    r->matched = rc == VELO_SUCCESS && matched;
    rx_cache_give(r->wrapped);
    r->wrapped = NULL;
}

/* Opens the anchored pass of the scan at r->start. */
static void
rx_record_scan(velo_regex_run_t *r)
{
    size_t at = r->start;
    int seed = at > 0 ? (int)(unsigned char)r->text[at - 1] : -1;
    rx_run_open(&r->run, &r->bufs, r->prog->code, r->prog->size, r->prog->icase,
                r->prog->ngroups, r->text + at, r->len - at, r->submatch, at,
                seed, &r->budget, false);
}

/* The pass in progress has ended: end the record, or open its next pass. */
static void
rx_record_next(velo_regex_run_t *r)
{
    const rx_run_t *run = &r->run;
    if (run->rc != VELO_SUCCESS) {
        rx_record_end(r, run->rc, false);
        return;
    }
    switch (r->pass) {
    case RX_PASS_ONE:
        rx_record_end(r, VELO_SUCCESS,
                      run->matched && (r->mode != VELO_REGEX_RUN_FULL ||
                                       run->end == r->len));
        return;
    case RX_PASS_WRAPPED:
        if (!run->matched) {
            rx_record_end(r, VELO_SUCCESS, false);
            return;
        }
        rx_cache_give(r->wrapped);
        r->wrapped = NULL;
        r->pass = RX_PASS_SCAN;
        r->last = run->end;
        rx_record_scan(r); /* r->start is `from` */
        return;
    case RX_PASS_SCAN:
        if (run->matched) {
            rx_record_end(r, VELO_SUCCESS, true); /* the leftmost start */
            return;
        }
        if (r->start >= r->last || r->start >= r->len) {
            rx_record_end(r, VELO_SUCCESS, false);
            return;
        }
        r->start++;
        rx_record_scan(r);
        return;
    }
}

static int64_t
rx_budget_for(int64_t max_steps, size_t text_len, unsigned per_byte)
{
    int64_t budget = max_steps > 0 ? max_steps : VELO_CONFIG_REGEX_MAX_STEPS;
    uint64_t per_text = (uint64_t)text_len * per_byte;
    return per_text > (uint64_t)(INT64_MAX - budget)
               ? INT64_MAX
               : budget + (int64_t)per_text;
}

int64_t
velo_regex_run_budget(int64_t max_steps, size_t text_len)
{
    if (max_steps < 0) {
        return max_steps == INT64_MIN ? INT64_MAX : -max_steps;
    }
    return rx_budget_for(max_steps, text_len, VELO_CONFIG_REGEX_STEPS_PER_BYTE);
}

int64_t
velo_regex_run_line_budget(int64_t max_steps, size_t text_len)
{
    return rx_budget_for(max_steps < 0 ? 0 : max_steps, text_len,
                         VELO_CONFIG_REGEX_LINE_STEPS_PER_BYTE);
}

/* Starts the match in the zeroed record @p r: its work storage is @p stack
 * when that fits the programs (velo_regex_run's one-go call, which keeps
 * the stack path rx_run_buffer has), else heap. Never fails: an error is the
 * record's answer. */
static void
rx_record_init(velo_regex_run_t *r, const char *pattern, const char *text,
               size_t text_len, velo_regex_run_mode_t mode, int64_t from,
               int64_t max_program, int64_t max_steps, const rx_bufs_t *stack)
{
    r->text = text;
    r->len = text_len;
    r->mode = mode;
    /* Set before any early end, so a run that never starts leaves a carried
     * budget whole. */
    r->budget = velo_regex_run_budget(max_steps, r->len);
    /* Compiled first, so a bad pattern is an error wherever `from` is. */
    r->prog =
        rx_cache_take(pattern, mode == VELO_REGEX_RUN_SEARCH, max_program);
    if (r->prog == NULL) {
        /* the caller asks velo_regex_check */
        rx_record_end(r, VELO_ERROR_REGEX_SYNTAX, false);
        return;
    }
    r->ngroups = (int)r->prog->ngroups;
    if (from < 0 || (uint64_t)from > r->len ||
        (mode != VELO_REGEX_RUN_LEFTMOST && from != 0)) {
        rx_record_end(r, VELO_SUCCESS, false); /* nothing starts there */
        return;
    }
    if (mode == VELO_REGEX_RUN_LEFTMOST) {
        r->wrapped = rx_cache_take(pattern, true, max_program);
        if (r->wrapped == NULL) {
            rx_record_end(r, VELO_ERROR_REGEX_SYNTAX, false);
            return;
        }
    }
    size_t size = r->prog->size;
    if (r->wrapped != NULL && r->wrapped->size > size) {
        size = r->wrapped->size;
    }
    /* SEARCH runs the `.*(?:...)` wrapping, which needs no captures. */
    size_t stride =
        mode == VELO_REGEX_RUN_SEARCH ? 0 : rx_row_slots(r->ngroups);
    if (stack != NULL && size <= stack->size &&
        2 * size * stride <= stack->caps_slots) {
        r->bufs = *stack;
    } else if (rx_bufs_alloc(&r->bufs, size, 2 * size * stride)) {
        r->bufs_owned = true;
    } else {
        rx_record_end(r, VELO_ERROR_OUT_OF_MEMORY, false);
        return;
    }
    if (mode == VELO_REGEX_RUN_LEFTMOST) {
        r->pass = RX_PASS_WRAPPED;
        r->start = (size_t)from;
        int seed = from > 0 ? (int)(unsigned char)text[from - 1] : -1;
        rx_run_open(&r->run, &r->bufs, r->wrapped->code, r->wrapped->size,
                    r->wrapped->icase, r->wrapped->ngroups, text + from,
                    r->len - (size_t)from, NULL, (size_t)from, seed, &r->budget,
                    true);
    } else {
        r->pass = RX_PASS_ONE;
        rx_run_open(&r->run, &r->bufs, r->prog->code, r->prog->size,
                    r->prog->icase, r->ngroups, text, r->len,
                    mode == VELO_REGEX_RUN_SEARCH ? NULL : r->submatch, 0, -1,
                    &r->budget, mode == VELO_REGEX_RUN_SEARCH);
    }
}

/* Gives back what @p r holds; the record itself is the caller's. */
static void
rx_record_fini(velo_regex_run_t *r)
{
    rx_cache_give(r->wrapped);
    rx_cache_give(r->prog);
    if (r->bufs_owned) {
        rx_bufs_free(&r->bufs);
    }
}

static bool
rx_mode_ok(velo_regex_run_mode_t mode)
{
    return mode >= VELO_REGEX_RUN_SEARCH && mode <= VELO_REGEX_RUN_LEFTMOST;
}

velo_error_code_t
velo_regex_run_create_n(const char *pattern, const char *text, size_t text_len,
                        velo_regex_run_mode_t mode, int64_t from,
                        int64_t max_program, int64_t max_steps,
                        velo_regex_run_t **out)
{
    if (out == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (text == NULL && text_len == 0) {
        text = "";
    }
    if (pattern == NULL || text == NULL || !rx_mode_ok(mode)) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    velo_regex_run_t *r = calloc(1, sizeof *r);
    if (r == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    rx_record_init(r, pattern, text, text_len, mode, from, max_program,
                   max_steps, NULL);
    *out = r;
    return VELO_SUCCESS;
}

velo_error_code_t
velo_regex_run_create(const char *pattern, const char *text,
                      velo_regex_run_mode_t mode, int64_t from,
                      int64_t max_program, int64_t max_steps,
                      velo_regex_run_t **out)
{
    if (out != NULL) {
        *out = NULL;
    }
    if (text == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    return velo_regex_run_create_n(pattern, text, strlen(text), mode, from,
                                   max_program, max_steps, out);
}

bool
velo_regex_run_step(velo_regex_run_t *r, int64_t quantum)
{
    if (r == NULL) {
        return true;
    }
    int64_t left = quantum;
    while (!r->done) {
        if (quantum > 0 && left <= 0) {
            return false;
        }
        bool ended = rx_run_advance(&r->run, quantum > 0 ? left : 0);
        left -= r->run.spent;
        if (!ended) {
            return false;
        }
        rx_record_next(r);
        left -= r->run.spent; /* a new pass's setup */
    }
    return true;
}

velo_error_code_t
velo_regex_run_result(const velo_regex_run_t *r, int64_t *spans, size_t cap,
                      int64_t *out_groups)
{
    if (r == NULL || out_groups == NULL || (spans == NULL && cap > 0)) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    *out_groups = 0;
    if (!r->done) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    if (r->rc == VELO_SUCCESS && r->matched) {
        *out_groups = r->mode == VELO_REGEX_RUN_SEARCH
                          ? 1
                          : rx_spans_write(r->submatch, r->ngroups, spans, cap);
    }
    return r->rc;
}

void
velo_regex_run_destroy(velo_regex_run_t *r)
{
    if (r == NULL) {
        return;
    }
    rx_record_fini(r);
    free(r);
}

int64_t
velo_regex_run_budget_left(const velo_regex_run_t *r)
{
    return r == NULL || r->budget < 0 ? 0 : r->budget;
}

velo_error_code_t
velo_regex_run_left_n(const char *pattern, const char *text, size_t text_len,
                      velo_regex_run_mode_t mode, int64_t from,
                      int64_t max_program, int64_t max_steps, int64_t *spans,
                      size_t cap, int64_t *out_groups, int64_t *left)
{
    if (text == NULL && text_len == 0) {
        text = "";
    }
    if (pattern == NULL || text == NULL || out_groups == NULL ||
        (spans == NULL && cap > 0) || !rx_mode_ok(mode)) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    *out_groups = 0;
    /* The one-go call keeps rx_run_buffer's stack storage. */
    velo_regex_thread_t lists[2 * VELO_CONFIG_REGEX_MAX_THREADS];
    int32_t seen[2 * VELO_CONFIG_REGEX_MAX_INSTR];
    rx_frame_t frames[RX_STACK_NEED(VELO_CONFIG_REGEX_MAX_INSTR)];
    size_t caps[RX_CAPS_STACK_SLOTS];
    rx_bufs_t stack = {lists,
                       lists + VELO_CONFIG_REGEX_MAX_THREADS,
                       seen,
                       seen + VELO_CONFIG_REGEX_MAX_INSTR,
                       frames,
                       caps,
                       RX_CAPS_STACK_SLOTS,
                       (size_t)VELO_CONFIG_REGEX_MAX_INSTR};
    velo_regex_run_t r = {0};
    rx_record_init(&r, pattern, text, text_len, mode, from, max_program,
                   max_steps, &stack);
    (void)velo_regex_run_step(&r, 0);
    velo_error_code_t e = velo_regex_run_result(&r, spans, cap, out_groups);
    if (left != NULL) {
        *left = velo_regex_run_budget_left(&r);
    }
    rx_record_fini(&r);
    return e;
}

velo_error_code_t
velo_regex_run_n(const char *pattern, const char *text, size_t text_len,
                 velo_regex_run_mode_t mode, int64_t from, int64_t max_program,
                 int64_t max_steps, int64_t *spans, size_t cap,
                 int64_t *out_groups)
{
    return velo_regex_run_left_n(pattern, text, text_len, mode, from,
                                 max_program, max_steps, spans, cap, out_groups,
                                 NULL);
}

velo_error_code_t
velo_regex_run(const char *pattern, const char *text,
               velo_regex_run_mode_t mode, int64_t from, int64_t max_program,
               int64_t max_steps, int64_t *spans, size_t cap,
               int64_t *out_groups)
{
    if (text == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    return velo_regex_run_n(pattern, text, strlen(text), mode, from,
                            max_program, max_steps, spans, cap, out_groups);
}
