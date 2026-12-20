/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/* The `logging` channel (docs/logging-design.md sections 4-8): the program's
 * own records, beside the runtime's diagnostics in log.c and independent of
 * them. The level is read atomically on every record; the format and the
 * destination are published under one lock, which a record holds while it
 * renders and writes, so a forced reconfiguration never closes a stream a
 * record is writing. */

#include <errno.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "velo/core/sync.h"
#include "velo/timer.h"
#include "velo/utils/log.h"

typedef enum {
    FMT_TEXT,
    FMT_ASCTIME,
    FMT_LEVELNAME,
    FMT_LEVELNO,
    FMT_NAME,
    FMT_MESSAGE,
} fmt_kind_t;

/* One piece of a parsed format: literal text, or a `%(key)s` hole with its
 * `-` (left-justify) flag and minimum width. */
typedef struct {
    fmt_kind_t kind;
    bool left;
    uint32_t width;
    const char *text; /* FMT_TEXT: points into the format's own copy */
    size_t len;
} fmt_tok_t;

typedef struct {
    char *src;       /* the copy FMT_TEXT pieces point into */
    fmt_tok_t *toks; /* NULL: the default format */
    size_t ntoks;
    bool has_asctime;
} fmt_t;

/* `%(levelname)s:%(name)s:%(message)s`, Python's default. */
static const fmt_tok_t k_default_toks[] = {
    {FMT_LEVELNAME, false, 0, NULL, 0}, {FMT_TEXT, false, 0, ":", 1},
    {FMT_NAME, false, 0, NULL, 0},      {FMT_TEXT, false, 0, ":", 1},
    {FMT_MESSAGE, false, 0, NULL, 0},
};

static const struct {
    const char *name;
    fmt_kind_t kind;
} k_keys[] = {
    {"asctime", FMT_ASCTIME}, {"levelname", FMT_LEVELNAME},
    {"levelno", FMT_LEVELNO}, {"name", FMT_NAME},
    {"message", FMT_MESSAGE},
};

/* A logger's own level (`Logger.set_level`), keyed by its exact name. */
typedef struct {
    char *name;
    size_t len;
    int64_t level;
} named_level_t;

/* The root logger's level: the threshold of every record whose logger has no
 * level of its own. */
static atomic_int_least64_t g_logging_level = VELO_LOGGING_WARNING;
static velo_mutex_t *_Atomic g_logging_lock;
/* How many loggers have a level of their own, read without the lock: none,
 * and a record's check is the root's one atomic load. */
static atomic_size_t g_logging_nnamed;
/* Under g_logging_lock. */
static bool g_logging_configured;
static fmt_t g_logging_fmt;
static char *g_logging_datefmt; /* NULL: Python's default asctime */
static FILE *g_logging_file;    /* NULL: the process's stderr */
static size_t g_logging_max_message = VELO_LOGGING_MAX_MESSAGE_DEFAULT;
static named_level_t *g_logging_named;
static size_t g_logging_named_cap;

/* Made once, never freed: a record on another thread may hold it at exit. */
static velo_mutex_t *
logging_lock(void)
{
    velo_mutex_t *lock =
        atomic_load_explicit(&g_logging_lock, memory_order_acquire);
    if (lock != NULL) {
        return lock;
    }
    velo_mutex_t *mine = velo_mutex_create();
    if (mine == NULL) {
        return NULL;
    }
    if (atomic_compare_exchange_strong_explicit(&g_logging_lock, &lock, mine,
                                                memory_order_acq_rel,
                                                memory_order_acquire)) {
        return mine;
    }
    velo_mutex_destroy(mine);
    return lock;
}

static void
fmt_free(fmt_t *f)
{
    free(f->src);
    free(f->toks);
    *f = (fmt_t){0};
}

static bool
fmt_push(fmt_t *f, size_t *cap, fmt_tok_t t)
{
    if (f->ntoks == *cap) {
        size_t grown_cap = *cap == 0 ? 8 : *cap * 2;
        fmt_tok_t *grown = realloc(f->toks, grown_cap * sizeof(*grown));
        if (grown == NULL) {
            return false;
        }
        f->toks = grown;
        *cap = grown_cap;
    }
    f->toks[f->ntoks++] = t;
    return true;
}

/* Parse @p format into @p out: `%(key)s` with an optional `-` and width,
 * `%(levelno)d`, and `%%`. False with a message in @p err for an unknown key,
 * a malformed hole, or no memory. */
static bool
fmt_parse(const char *format, fmt_t *out, char *err, size_t errcap)
{
    *out = (fmt_t){0};
    size_t len = strlen(format);
    out->src = malloc(len + 1);
    if (out->src == NULL) {
        snprintf(err, errcap, "out of memory");
        return false;
    }
    memcpy(out->src, format, len + 1);
    const char *s = out->src;
    size_t cap = 0;
    size_t i = 0;
    while (i < len) {
        size_t start = i;
        while (i < len && s[i] != '%') {
            i++;
        }
        if (i > start &&
            !fmt_push(out, &cap,
                      (fmt_tok_t){FMT_TEXT, false, 0, s + start, i - start})) {
            goto oom;
        }
        if (i == len) {
            break;
        }
        i++; /* past '%' */
        if (i < len && s[i] == '%') {
            if (!fmt_push(out, &cap,
                          (fmt_tok_t){FMT_TEXT, false, 0, s + i, 1})) {
                goto oom;
            }
            i++;
            continue;
        }
        if (i >= len || s[i] != '(') {
            goto malformed;
        }
        size_t key = ++i;
        while (i < len && s[i] != ')') {
            i++;
        }
        if (i == len) {
            goto malformed;
        }
        size_t key_len = i - key;
        i++; /* past ')' */
        fmt_tok_t t = {FMT_TEXT, false, 0, NULL, 0};
        if (i < len && s[i] == '-') {
            t.left = true;
            i++;
        }
        while (i < len && s[i] >= '0' && s[i] <= '9') {
            if (t.width > 9999) {
                goto malformed;
            }
            t.width = t.width * 10 + (uint32_t)(s[i] - '0');
            i++;
        }
        if (i == len) {
            goto malformed;
        }
        char conv = s[i++];
        bool known = false;
        for (size_t k = 0; k < sizeof k_keys / sizeof k_keys[0]; k++) {
            if (strlen(k_keys[k].name) == key_len &&
                memcmp(k_keys[k].name, s + key, key_len) == 0) {
                t.kind = k_keys[k].kind;
                known = true;
            }
        }
        if (!known) {
            snprintf(err, errcap, "unknown format key '%.*s' in '%s'",
                     (int)key_len, s + key, format);
            fmt_free(out);
            return false;
        }
        if (conv != 's' && !(conv == 'd' && t.kind == FMT_LEVELNO)) {
            goto malformed;
        }
        out->has_asctime |= t.kind == FMT_ASCTIME;
        if (!fmt_push(out, &cap, t)) {
            goto oom;
        }
    }
    return true;
malformed:
    snprintf(err, errcap, "malformed format '%s'", format);
    fmt_free(out);
    return false;
oom:
    snprintf(err, errcap, "out of memory");
    fmt_free(out);
    return false;
}

/* The `strftime` conversions a datefmt may use: C89's, which every C
 * runtime velo targets implements (an unknown one is undefined, and a
 * Windows CRT stops the program on it). */
static const char k_datefmt_convs[] = "aAbBcdHIjmMpSUwWxXyYZ%";

/* False, with the reason in @p err, for a datefmt holding a conversion
 * outside k_datefmt_convs or ending in a lone `%`. */
static bool
datefmt_ok(const char *datefmt, char *err, size_t errcap)
{
    for (size_t i = 0; datefmt[i] != '\0'; i++) {
        if (datefmt[i] != '%') {
            continue;
        }
        char c = datefmt[++i];
        if (c == '\0') {
            snprintf(err, errcap, "datefmt '%s' ends in a lone '%%'", datefmt);
            return false;
        }
        if (strchr(k_datefmt_convs, c) == NULL) {
            snprintf(err, errcap, "unknown datefmt directive '%%%c' in '%s'", c,
                     datefmt);
            return false;
        }
    }
    return true;
}

/* A record's line: a stack buffer, a heap one past it. */
typedef struct {
    char *p;
    size_t n;
    size_t cap;
    bool oom;
    char stk[1024];
} line_t;

static void
line_put(line_t *b, const char *s, size_t n)
{
    if (b->oom || n == 0) {
        return;
    }
    if (b->n + n + 2 > b->cap) { /* room for the newline and the NUL */
        size_t cap = b->cap * 2;
        while (cap < b->n + n + 2) {
            cap *= 2;
        }
        char *grown = b->p == b->stk ? malloc(cap) : realloc(b->p, cap);
        if (grown == NULL) {
            b->oom = true;
            return;
        }
        if (b->p == b->stk) {
            memcpy(grown, b->stk, b->n);
        }
        b->p = grown;
        b->cap = cap;
    }
    memcpy(b->p + b->n, s, n);
    b->n += n;
}

static void
line_pad(line_t *b, size_t n)
{
    static const char spaces[] = "                ";
    while (n > 0) {
        size_t k = n < sizeof spaces - 1 ? n : sizeof spaces - 1;
        line_put(b, spaces, k);
        n -= k;
    }
}

/* A field of @p s then @p tail (either may be empty), padded as one. */
static void
line_field2(line_t *b, const fmt_tok_t *t, const char *s, size_t n,
            const char *tail, size_t tail_n)
{
    size_t w = n + tail_n;
    size_t pad = t->width > w ? t->width - w : 0;
    if (!t->left) {
        line_pad(b, pad);
    }
    line_put(b, s, n);
    line_put(b, tail, tail_n);
    if (t->left) {
        line_pad(b, pad);
    }
}

static void
line_field(line_t *b, const fmt_tok_t *t, const char *s, size_t n)
{
    line_field2(b, t, s, n, NULL, 0);
}

/* How many of @p msg's @p len bytes a record keeps under the bound @p max
 * (0: all): at most @p max, never splitting a valid UTF-8 sequence, so the
 * line stays valid text whenever the message was. */
static size_t
message_keep(const char *msg, size_t len, size_t max)
{
    if (max == 0 || len <= max) {
        return len;
    }
    size_t k = max;
    size_t floor = max > 3 ? max - 3 : 0; /* a sequence is at most 4 bytes */
    while (k > floor && ((unsigned char)msg[k] & 0xC0u) == 0x80u) {
        k--;
    }
    return k;
}

/* Python's name for @p level, else `Level <n>`, into @p buf. */
static size_t
level_name(int64_t level, char *buf, size_t cap)
{
    const char *name = NULL;
    switch (level) {
    case VELO_LOGGING_NOTSET:
        name = "NOTSET";
        break;
    case VELO_LOGGING_DEBUG:
        name = "DEBUG";
        break;
    case VELO_LOGGING_INFO:
        name = "INFO";
        break;
    case VELO_LOGGING_WARNING:
        name = "WARNING";
        break;
    case VELO_LOGGING_ERROR:
        name = "ERROR";
        break;
    case VELO_LOGGING_CRITICAL:
        name = "CRITICAL";
        break;
    default:
        break;
    }
    int n = name != NULL ? snprintf(buf, cap, "%s", name)
                         : snprintf(buf, cap, "Level %lld", (long long)level);
    return n < 0 ? 0 : (size_t)n;
}

/* The local time of @p ns. */
static struct tm
local_tm(uint64_t ns)
{
    time_t secs = (time_t)(ns / 1000000000u);
    struct tm tm = {0};
#if defined(_WIN32)
    const struct tm *now = localtime(&secs); /* the CRT's is per thread */
    if (now != NULL) {
        tm = *now;
    }
#else
    localtime_r(&secs, &tm);
#endif
    return tm;
}

/* Python's default asctime, `2026-11-21 16:58:40,123`, local time; seconds
 * and milliseconds come from ONE clock read, so they never straddle. */
static size_t
asctime_text(uint64_t ns, char *buf, size_t cap)
{
    unsigned ms = (unsigned)(ns / 1000000u % 1000u);
    struct tm tm = local_tm(ns);
    size_t n = strftime(buf, cap, "%Y-%m-%d %H:%M:%S", &tm);
    int m = snprintf(buf + n, cap - n, ",%03u", ms);
    return m < 0 ? n : n + (size_t)m;
}

/* The asctime field under a datefmt (Python's: the pattern alone, no
 * milliseconds), grown until it fits; an empty field when no memory. */
static void
datefmt_field(line_t *b, const fmt_tok_t *t, const char *datefmt, uint64_t ns)
{
    if (datefmt[0] == '\0') {
        line_field(b, t, "", 0);
        return;
    }
    struct tm tm = local_tm(ns);
    char stk[128];
    char *buf = stk;
    size_t cap = sizeof stk;
    size_t n = strftime(buf, cap, datefmt, &tm);
    /* 0 is "did not fit" (the pattern is not empty, and no validated
     * conversion yields nothing in the C locale), bounded at 64 KiB. */
    while (n == 0 && cap < ((size_t)1 << 16)) {
        cap *= 2;
        char *grown = buf == stk ? malloc(cap) : realloc(buf, cap);
        if (grown == NULL) {
            break;
        }
        buf = grown;
        n = strftime(buf, cap, datefmt, &tm);
    }
    line_field(b, t, buf, n);
    if (buf != stk) {
        free(buf);
    }
}

static void
render(line_t *b, const fmt_tok_t *toks, size_t ntoks, const char *datefmt,
       uint64_t ns, int64_t level, const char *name, size_t name_len,
       const char *msg, size_t msg_len)
{
    char tmp[64];
    char cut[48];
    size_t keep = message_keep(msg, msg_len, g_logging_max_message);
    size_t cut_n = 0;
    if (keep < msg_len) {
        int n =
            snprintf(cut, sizeof cut, "... (%zu bytes cut)", msg_len - keep);
        cut_n = n < 0 ? 0 : (size_t)n;
    }
    for (size_t i = 0; i < ntoks; i++) {
        const fmt_tok_t *t = &toks[i];
        switch (t->kind) {
        case FMT_TEXT:
            line_put(b, t->text, t->len);
            break;
        case FMT_ASCTIME:
            if (datefmt != NULL) {
                datefmt_field(b, t, datefmt, ns);
            } else {
                line_field(b, t, tmp, asctime_text(ns, tmp, sizeof tmp));
            }
            break;
        case FMT_LEVELNAME:
            line_field(b, t, tmp, level_name(level, tmp, sizeof tmp));
            break;
        case FMT_LEVELNO: {
            int n = snprintf(tmp, sizeof tmp, "%lld", (long long)level);
            line_field(b, t, tmp, n < 0 ? 0 : (size_t)n);
            break;
        }
        case FMT_NAME:
            line_field(b, t, name, name_len);
            break;
        case FMT_MESSAGE:
            line_field2(b, t, msg, keep, cut, cut_n);
            break;
        }
    }
}

bool
velo_logging_enabled(int64_t level)
{
    return level >=
           atomic_load_explicit(&g_logging_level, memory_order_relaxed);
}

/* The root logger is the one named `root` (`get_logger()`): its level is
 * the channel's threshold, never an entry of the table. */
static bool
is_root(const char *name, size_t len)
{
    return len == 4 && memcmp(name, "root", 4) == 0;
}

/* Does the level of the logger named @p name come from the table? Read
 * without the lock: with no entry, the root's level decides. */
static bool
named_may_apply(const char *name, size_t len)
{
    return !is_root(name, len) &&
           atomic_load_explicit(&g_logging_nnamed, memory_order_relaxed) != 0;
}

/* The table index of @p name, or g_logging_nnamed when it has none. Under
 * the lock. */
static size_t
named_find(const char *name, size_t len)
{
    size_t n = atomic_load_explicit(&g_logging_nnamed, memory_order_relaxed);
    for (size_t i = 0; i < n; i++) {
        if (g_logging_named[i].len == len &&
            (len == 0 || memcmp(g_logging_named[i].name, name, len) == 0)) {
            return i;
        }
    }
    return n;
}

/* The level a record of logger @p name must clear: its own, else the
 * root's. Under the lock. */
static int64_t
effective_level(const char *name, size_t len)
{
    size_t i = named_find(name, len);
    if (i < atomic_load_explicit(&g_logging_nnamed, memory_order_relaxed)) {
        return g_logging_named[i].level;
    }
    return atomic_load_explicit(&g_logging_level, memory_order_relaxed);
}

bool
velo_logging_enabled_for(int64_t level, const char *name, size_t name_len)
{
    if (!named_may_apply(name, name_len)) {
        return velo_logging_enabled(level);
    }
    velo_mutex_t *lock = logging_lock();
    if (lock == NULL) {
        return velo_logging_enabled(level);
    }
    velo_mutex_lock(lock);
    bool on = level >= effective_level(name, name_len);
    velo_mutex_unlock(lock);
    return on;
}

bool
velo_logging_set_level(const char *name, size_t name_len, int64_t level)
{
    if (is_root(name, name_len)) {
        atomic_store_explicit(&g_logging_level, level, memory_order_relaxed);
        return true;
    }
    velo_mutex_t *lock = logging_lock();
    if (lock == NULL) {
        return false;
    }
    velo_mutex_lock(lock);
    size_t n = atomic_load_explicit(&g_logging_nnamed, memory_order_relaxed);
    size_t i = named_find(name, name_len);
    bool ok = true;
    if (i < n && level == VELO_LOGGING_NOTSET) {
        free(g_logging_named[i].name); /* back to the root's level */
        g_logging_named[i] = g_logging_named[n - 1];
        atomic_store_explicit(&g_logging_nnamed, n - 1, memory_order_relaxed);
    } else if (i < n) {
        g_logging_named[i].level = level;
    } else if (level != VELO_LOGGING_NOTSET) {
        char *copy = malloc(name_len + 1);
        if (copy != NULL && n == g_logging_named_cap) {
            size_t cap = n == 0 ? 8 : 2 * n;
            named_level_t *grown =
                realloc(g_logging_named, cap * sizeof(*grown));
            if (grown == NULL) {
                free(copy);
                copy = NULL;
            } else {
                g_logging_named = grown;
                g_logging_named_cap = cap;
            }
        }
        ok = copy != NULL;
        if (ok) {
            if (name_len > 0) {
                memcpy(copy, name, name_len);
            }
            copy[name_len] = '\0';
            g_logging_named[n] = (named_level_t){copy, name_len, level};
            atomic_store_explicit(&g_logging_nnamed, n + 1,
                                  memory_order_relaxed);
        }
    }
    velo_mutex_unlock(lock);
    return ok;
}

int64_t
velo_logging_level(const char *name, size_t name_len)
{
    if (is_root(name, name_len)) {
        return atomic_load_explicit(&g_logging_level, memory_order_relaxed);
    }
    if (!named_may_apply(name, name_len)) {
        return VELO_LOGGING_NOTSET;
    }
    velo_mutex_t *lock = logging_lock();
    if (lock == NULL) {
        return VELO_LOGGING_NOTSET;
    }
    velo_mutex_lock(lock);
    size_t i = named_find(name, name_len);
    int64_t level =
        i < atomic_load_explicit(&g_logging_nnamed, memory_order_relaxed)
            ? g_logging_named[i].level
            : VELO_LOGGING_NOTSET;
    velo_mutex_unlock(lock);
    return level;
}

void
velo_logging_record(int64_t level, const char *name, size_t name_len,
                    const char *msg, size_t msg_len)
{
    bool named = named_may_apply(name, name_len);
    if (!named && !velo_logging_enabled(level)) {
        return;
    }
    velo_mutex_t *lock = logging_lock();
    if (lock == NULL) {
        return; /* out of memory: the record is dropped */
    }
    velo_mutex_lock(lock);
    if (named && level < effective_level(name, name_len)) {
        velo_mutex_unlock(lock);
        return;
    }
    const fmt_tok_t *toks = g_logging_fmt.toks;
    size_t ntoks = g_logging_fmt.ntoks;
    bool clock = g_logging_fmt.has_asctime;
    if (toks == NULL) {
        toks = k_default_toks;
        ntoks = sizeof k_default_toks / sizeof k_default_toks[0];
        clock = false;
    }
    line_t b;
    b.p = b.stk;
    b.n = 0;
    b.cap = sizeof b.stk;
    b.oom = false;
    render(&b, toks, ntoks, g_logging_datefmt,
           clock ? velo_clock_realtime_ns() : 0, level, name, name_len, msg,
           msg_len);
    /* Out of memory: the part that fit, still one whole line. */
    b.p[b.n] = '\n';
    b.p[b.n + 1] = '\0';
    (void)velo_log_line_write(g_logging_file != NULL ? g_logging_file : stderr,
                              b.p, b.n + 1);
    velo_mutex_unlock(lock);
    if (b.p != b.stk) {
        free(b.p);
    }
}

bool
velo_logging_configure(int64_t level, const char *format, const char *datefmt,
                       const char *path, const char *mode, int64_t max_message,
                       bool force, char *err, size_t errcap)
{
    velo_mutex_t *lock = logging_lock();
    if (lock == NULL) {
        (void)snprintf(err, errcap, "out of memory");
        return false;
    }
    velo_mutex_lock(lock);
    if (g_logging_configured && !force) {
        velo_mutex_unlock(lock); /* Python's: the first call wins */
        return true;
    }
    bool to_file = path != NULL && path[0] != '\0';
    bool append = !to_file || mode == NULL || strcmp(mode, "a") == 0;
    if (!append && strcmp(mode, "w") != 0) {
        velo_mutex_unlock(lock);
        snprintf(err, errcap, "filemode must be 'a' or 'w', not '%s'", mode);
        return false;
    }
    if (max_message < 0) {
        velo_mutex_unlock(lock);
        snprintf(err, errcap, "max_message_bytes must be 0 or more, not %lld",
                 (long long)max_message);
        return false;
    }
    char *dfmt = NULL;
    if (datefmt != NULL && datefmt[0] != '\0') {
        if (!datefmt_ok(datefmt, err, errcap)) {
            velo_mutex_unlock(lock);
            return false;
        }
        size_t dlen = strlen(datefmt);
        dfmt = malloc(dlen + 1);
        if (dfmt == NULL) {
            velo_mutex_unlock(lock);
            snprintf(err, errcap, "out of memory");
            return false;
        }
        memcpy(dfmt, datefmt, dlen + 1);
    }
    fmt_t fmt = {0};
    if (format != NULL && !fmt_parse(format, &fmt, err, errcap)) {
        velo_mutex_unlock(lock);
        free(dfmt);
        return false;
    }
    FILE *file = NULL;
    if (to_file) {
        /* binary, like every velo message stream (text_out.h) */
        file = fopen(path, append ? "ab" : "wb");
        if (file == NULL) {
            velo_mutex_unlock(lock);
            snprintf(err, errcap, "cannot open log file '%s': %s", path,
                     strerror(errno));
            fmt_free(&fmt);
            free(dfmt);
            return false;
        }
    }
    if (g_logging_file != NULL) {
        fclose(g_logging_file);
    }
    g_logging_file = file;
    fmt_free(&g_logging_fmt);
    g_logging_fmt = fmt;
    free(g_logging_datefmt);
    g_logging_datefmt = dfmt;
    g_logging_max_message = (uint64_t)max_message >= (uint64_t)SIZE_MAX
                                ? SIZE_MAX
                                : (size_t)max_message;
    if (level != VELO_LOGGING_UNSET) {
        atomic_store_explicit(&g_logging_level, level, memory_order_relaxed);
    }
    g_logging_configured = true;
    velo_mutex_unlock(lock);
    return true;
}

void
velo_logging_reset(void)
{
    velo_mutex_t *lock = logging_lock();
    if (lock == NULL) {
        return;
    }
    velo_mutex_lock(lock);
    if (g_logging_file != NULL) {
        fclose(g_logging_file);
        g_logging_file = NULL;
    }
    fmt_free(&g_logging_fmt);
    free(g_logging_datefmt);
    g_logging_datefmt = NULL;
    g_logging_max_message = VELO_LOGGING_MAX_MESSAGE_DEFAULT;
    size_t n = atomic_load_explicit(&g_logging_nnamed, memory_order_relaxed);
    for (size_t i = 0; i < n; i++) {
        free(g_logging_named[i].name);
    }
    free(g_logging_named);
    g_logging_named = NULL;
    g_logging_named_cap = 0;
    atomic_store_explicit(&g_logging_nnamed, 0, memory_order_relaxed);
    g_logging_configured = false;
    atomic_store_explicit(&g_logging_level, VELO_LOGGING_WARNING,
                          memory_order_relaxed);
    velo_mutex_unlock(lock);
}
