/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file shell_scope.c
 * @brief The velo shell's scopes, walks and jobs (see velo/apps/shell_host.h).
 *
 * A scope is what a subshell copies: variables with their export and readonly
 * flags, functions, the positional parameters, `pipefail` and `$!`. Scope 0 is
 * the process's, made at its first use from the environment, every name of
 * which it exports. A handle is an index into a table under one lock; the
 * scope itself is touched by one task at a time, the one running in it, so its
 * contents take no lock and a returned string stays valid until that task
 * changes the scope.
 *
 * A walk is one run of a compiled line: the words of its running `for`s and the
 * word of its running `case`s, by depth. A job is a list that `&` started: it
 * waits in a queue until the task holding the run's jobs takes it, woken by a
 * byte on a socket it parks on.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/apps/shell_host.h"
#include "velo/file.h"
#include "velo/ipc.h"
#include "velo/launcher.h"
#include "velo/session.h"
#include "velo/subprocess.h"
#include "velo/task_stdio.h"
#include "velo/types.h"

#if defined(_WIN32)
#include <io.h>
#include <wchar.h>
#include <windows.h>
#else
#include <fcntl.h> /* AT_SYMLINK_NOFOLLOW */
#include <sys/stat.h>
#include <unistd.h>
extern char **environ;
#endif

typedef struct scope_var {
    struct scope_var *next;
    char *name;
    char *value; /* NULL while unset; a flag may still hold. */
    bool exported;
    bool readonly;
} scope_var_t;

typedef struct scope_func {
    struct scope_func *next;
    char *name;
    char *body;
} scope_func_t;

/* A list of words: the positional parameters, or a `for`'s. */
typedef struct {
    char **words;
    size_t count;
    size_t cap;
} scope_words_t;

/* What an assignment before a command replaced, to put back after it. */
typedef struct scope_save {
    struct scope_save *next;
    char *name;
    char *value; /* NULL: it was unset. */
    bool exported;
} scope_save_t;

/* The parameters a function call replaced, to put back at its return. */
typedef struct scope_frame {
    struct scope_frame *next;
    scope_words_t args;
} scope_frame_t;

typedef struct {
    scope_var_t *vars;
    scope_func_t *funcs;
    scope_words_t args;    /* $1 on; $0 is g_name. */
    scope_words_t pending; /* The next call's, while its words expand. */
    scope_frame_t *frames;
    scope_save_t *saves;
    unsigned depth; /* Calls and subshells between here and the process. */
    bool pipefail;
    int64_t last_job;
    int64_t job; /* The job this scope runs in, 0 for none. */
    int64_t subst_status;
    velo_session_t *session; /* What its lines run under, or NULL. */
    bool entered;            /* Bound by velo_apps_shell_scope_enter. */
    velo_session_t *saved;   /* The binding that put in place. */
    char *listing;           /* What velo_apps_shell_var_list last said. */
} scope_t;

typedef struct {
    scope_words_t words;
    size_t next;
    char *case_word;
} walk_depth_t;

typedef struct {
    bool used;
    walk_depth_t *depths;
    size_t ndepths;
} walk_t;

/* A job's text and status stay until it is forgotten: by a bare `wait`, as
 * dash keeps them, or by the prompt that told of its end. */
typedef struct {
    bool used;
    bool started;
    bool done;
    int64_t status;
    char *text;
    int64_t scope; /* The job's own, which it frees. */
    int64_t prior;
    int64_t signal; /* What `kill` asked, 0 for nothing. */
    bool stopped;   /* A line Ctrl-Z stopped, until `fg` or `bg`. */
    bool reported;  /* Its end was told: by `wait`, `jobs` or a prompt. */
    int depth;      /* A REPL line's: the depth of the prompt it ran at;
                     * -1 for a job `&` started. */
} job_t;

static atomic_flag g_lock = ATOMIC_FLAG_INIT;
static scope_t **g_scopes;
static size_t g_nscopes;
static walk_t *g_walks;
static size_t g_nwalks;
static job_t *g_jobs;
/* The highest job id issued in this process: a bare number at or below it was
 * a job, so `kill` never reads it as a pid. */
static int64_t g_job_high;
static size_t g_njobs;
static char *g_name;

static void
table_lock(void)
{
    while (atomic_flag_test_and_set_explicit(&g_lock, memory_order_acquire)) {
    }
}

static void
table_unlock(void)
{
    atomic_flag_clear_explicit(&g_lock, memory_order_release);
}

static char *
text_copy(const char *text)
{
    size_t n = strlen(text) + 1;
    char *copy = malloc(n);
    if (copy != NULL) {
        memcpy(copy, text, n);
    }
    return copy;
}

static void
words_clear(scope_words_t *w)
{
    for (size_t i = 0; i < w->count; i++) {
        free(w->words[i]);
    }
    free((void *)w->words);
    w->words = NULL;
    w->count = 0;
    w->cap = 0;
}

static bool
words_push(scope_words_t *w, const char *word)
{
    char *copy = text_copy(word);
    if (copy == NULL) {
        return false;
    }
    if (w->count == w->cap) {
        size_t cap = w->cap != 0 ? w->cap * 2 : 8;
        char **grown = (char **)realloc((void *)w->words, cap * sizeof(*grown));
        if (grown == NULL) {
            free(copy);
            return false;
        }
        w->words = grown;
        w->cap = cap;
    }
    w->words[w->count++] = copy;
    return true;
}

static bool
words_copy(scope_words_t *to, const scope_words_t *from)
{
    for (size_t i = 0; i < from->count; i++) {
        if (!words_push(to, from->words[i])) {
            return false;
        }
    }
    return true;
}

/* Windows' environment names ignore case, so a scope's do there too. */
static bool
name_equal(const char *a, const char *b)
{
#if defined(_WIN32)
    return _stricmp(a, b) == 0;
#else
    return strcmp(a, b) == 0;
#endif
}

static scope_var_t *
var_find(const scope_t *s, const char *name)
{
    for (scope_var_t *v = s->vars; v != NULL; v = v->next) {
        if (name_equal(v->name, name)) {
            return v;
        }
    }
    return NULL;
}

/* @p name's entry, made unset when there is none; NULL out of memory. */
static scope_var_t *
var_entry(scope_t *s, const char *name)
{
    scope_var_t *v = var_find(s, name);
    if (v != NULL) {
        return v;
    }
    v = calloc(1, sizeof(*v));
    char *key = v != NULL ? text_copy(name) : NULL;
    if (key == NULL) {
        free(v);
        return NULL;
    }
    v->name = key;
    v->next = s->vars;
    s->vars = v;
    return v;
}

static scope_func_t *
func_find(const scope_t *s, const char *name)
{
    for (scope_func_t *f = s->funcs; f != NULL; f = f->next) {
        if (strcmp(f->name, name) == 0) {
            return f;
        }
    }
    return NULL;
}

static void
scope_destroy(scope_t *s)
{
    if (s == NULL) {
        return;
    }
    while (s->vars != NULL) {
        scope_var_t *v = s->vars;
        s->vars = v->next;
        free(v->name);
        free(v->value);
        free(v);
    }
    while (s->funcs != NULL) {
        scope_func_t *f = s->funcs;
        s->funcs = f->next;
        free(f->name);
        free(f->body);
        free(f);
    }
    while (s->frames != NULL) {
        scope_frame_t *fr = s->frames;
        s->frames = fr->next;
        words_clear(&fr->args);
        free(fr);
    }
    while (s->saves != NULL) {
        scope_save_t *sv = s->saves;
        s->saves = sv->next;
        free(sv->name);
        free(sv->value);
        free(sv);
    }
    words_clear(&s->args);
    words_clear(&s->pending);
    velo_session_release(s->saved);
    velo_session_release(s->session);
    free(s->listing);
    free(s);
}

/* One `NAME=value` of the environment, exported; false out of memory. An
 * entry with no name, such as Windows' `=C:`, is skipped. */
static bool
scope_import(scope_t *s, const char *entry)
{
    const char *eq = strchr(entry, '=');
    if (eq == NULL || eq == entry || (size_t)(eq - entry) >= 256) {
        return true;
    }
    char name[256];
    memcpy(name, entry, (size_t)(eq - entry));
    name[eq - entry] = '\0';
    if (strcmp(name, "IFS") == 0 || var_find(s, name) != NULL) {
        return true;
    }
    scope_var_t *v = var_entry(s, name);
    char *value = v != NULL ? text_copy(eq + 1) : NULL;
    if (value == NULL) {
        return false;
    }
    v->value = value;
    v->exported = true;
    return true;
}

/* The process's scope: every name of the environment, exported. */
static scope_t *
scope_root_make(void)
{
    scope_t *s = calloc(1, sizeof(*s));
    if (s == NULL) {
        return NULL;
    }
    s->last_job = -1;
#if defined(_WIN32)
    /* The wide block: the ANSI one would lose what its code page cannot
     * hold, and a child's block is built back from UTF-8. */
    wchar_t *block = GetEnvironmentStringsW();
    bool ok = true;
    for (const wchar_t *e = block; ok && e != NULL && *e != L'\0';
         e += wcslen(e) + 1) {
        int n = WideCharToMultiByte(CP_UTF8, 0, e, -1, NULL, 0, NULL, NULL);
        char *entry = n > 0 ? malloc((size_t)n) : NULL;
        if (entry != NULL) {
            WideCharToMultiByte(CP_UTF8, 0, e, -1, entry, n, NULL, NULL);
            ok = scope_import(s, entry);
            free(entry);
        }
    }
    if (block != NULL) {
        FreeEnvironmentStringsW(block);
    }
#else
    bool ok = true;
    for (char **e = environ; ok && e != NULL && *e != NULL; e++) {
        ok = scope_import(s, *e);
    }
#endif
    if (!ok) {
        scope_destroy(s);
        return NULL;
    }
    return s;
}

/* The scope @p handle names; NULL for none. Scope 0 is made here. */
static scope_t *
scope_at(int64_t handle)
{
    scope_t *s = NULL;
    table_lock();
    if (handle == 0 && g_nscopes == 0) {
        g_scopes = (scope_t **)calloc(8, sizeof(*g_scopes));
        g_nscopes = g_scopes != NULL ? 8 : 0;
    }
    if (handle == 0 && g_nscopes > 0 && g_scopes[0] == NULL) {
        g_scopes[0] = scope_root_make();
    }
    if (handle >= 0 && (uint64_t)handle < g_nscopes) {
        s = g_scopes[handle];
    }
    table_unlock();
    return s;
}

/* Puts @p s in a free slot; its handle, or -1. */
static int64_t
scope_install(scope_t *s)
{
    int64_t handle = -1;
    table_lock();
    size_t i = 1;
    while (i < g_nscopes && g_scopes[i] != NULL) {
        i++;
    }
    if (i >= g_nscopes) {
        size_t cap = g_nscopes < 8 ? 8 : g_nscopes * 2;
        scope_t **grown =
            (scope_t **)realloc((void *)g_scopes, cap * sizeof(*grown));
        if (grown != NULL) {
            memset((void *)(grown + g_nscopes), 0,
                   (cap - g_nscopes) * sizeof(*grown));
            g_scopes = grown;
            g_nscopes = cap;
        }
    }
    if (i < g_nscopes) {
        g_scopes[i] = s;
        handle = (int64_t)i;
    }
    table_unlock();
    return handle;
}

static scope_t *
scope_copy(const scope_t *from)
{
    scope_t *s = calloc(1, sizeof(*s));
    if (s == NULL) {
        return NULL;
    }
    s->depth = from->depth + 1;
    s->pipefail = from->pipefail;
    s->last_job = from->last_job;
    s->job = from->job;
    bool ok = words_copy(&s->args, &from->args);
    scope_var_t **tail = &s->vars;
    for (const scope_var_t *v = from->vars; v != NULL && ok; v = v->next) {
        scope_var_t *c = calloc(1, sizeof(*c));
        ok = c != NULL;
        if (ok) {
            *tail = c;
            tail = &c->next;
            c->exported = v->exported;
            c->readonly = v->readonly;
            c->name = text_copy(v->name);
            c->value = v->value != NULL ? text_copy(v->value) : NULL;
            ok = c->name != NULL && (v->value == NULL || c->value != NULL);
        }
    }
    scope_func_t **ftail = &s->funcs;
    for (const scope_func_t *f = from->funcs; f != NULL && ok; f = f->next) {
        scope_func_t *c = calloc(1, sizeof(*c));
        ok = c != NULL;
        if (ok) {
            *ftail = c;
            ftail = &c->next;
            c->name = text_copy(f->name);
            c->body = text_copy(f->body);
            ok = c->name != NULL && c->body != NULL;
        }
    }
    if (!ok) {
        scope_destroy(s);
        return NULL;
    }
    return s;
}

int64_t
velo_apps_shell_scope_fork(int64_t scope, int64_t own_session)
{
    scope_t *from = scope_at(scope);
    if (from == NULL || from->depth >= VELO_APPS_SHELL_DEPTH_MAX) {
        return -1;
    }
    scope_t *s = scope_copy(from);
    if (s == NULL) {
        return -1;
    }
    s->session = own_session != 0 ? velo_session_create(NULL)
                                  : velo_session_retain(velo_session_current());
    if (s->session == NULL) {
        scope_destroy(s);
        return -1;
    }
    int64_t handle = scope_install(s);
    if (handle < 0) {
        scope_destroy(s);
    }
    return handle;
}

void
velo_apps_shell_scope_free(int64_t scope)
{
    if (scope <= 0) {
        return;
    }
    scope_t *s = NULL;
    table_lock();
    if ((uint64_t)scope < g_nscopes) {
        s = g_scopes[scope];
        g_scopes[scope] = NULL;
    }
    table_unlock();
    scope_destroy(s);
}

int64_t
velo_apps_shell_scope_enter(int64_t scope)
{
    scope_t *s = scope_at(scope);
    if (s == NULL || s->session == NULL) {
        return 0;
    }
    if (s->entered) {
        return -1;
    }
    velo_session_t *saved = velo_session_retain(velo_task_session_running());
    if (!velo_stdio_session_set(s->session)) {
        velo_session_release(saved);
        return -1;
    }
    s->entered = true;
    s->saved = saved;
    return 0;
}

void
velo_apps_shell_scope_leave(int64_t scope)
{
    scope_t *s = scope_at(scope);
    if (s == NULL || !s->entered) {
        return;
    }
    (void)velo_stdio_session_set(s->saved);
    velo_session_release(s->saved);
    s->saved = NULL;
    s->entered = false;
}

void
velo_apps_shell_scope_name(const char *name)
{
    char *copy = text_copy(name);
    table_lock();
    free(g_name);
    g_name = copy;
    table_unlock();
}

const char *
velo_apps_shell_var_get(int64_t scope, const char *name)
{
    const scope_t *s = scope_at(scope);
    const scope_var_t *v = s != NULL ? var_find(s, name) : NULL;
    return v != NULL && v->value != NULL ? v->value : "";
}

int64_t
velo_apps_shell_var_isset(int64_t scope, const char *name)
{
    const scope_t *s = scope_at(scope);
    const scope_var_t *v = s != NULL ? var_find(s, name) : NULL;
    return v != NULL && v->value != NULL;
}

int64_t
velo_apps_shell_var_set(int64_t scope, const char *name, const char *value)
{
    scope_t *s = scope_at(scope);
    if (s == NULL || strlen(value) > VELO_APPS_SHELL_VAR_MAX) {
        return VELO_APPS_SHELL_VAR_TOO_LONG;
    }
    scope_var_t *v = var_entry(s, name);
    if (v == NULL) {
        return VELO_APPS_SHELL_VAR_TOO_LONG;
    }
    if (v->readonly) {
        return VELO_APPS_SHELL_VAR_READONLY;
    }
    char *copy = text_copy(value);
    if (copy == NULL) {
        return VELO_APPS_SHELL_VAR_TOO_LONG;
    }
    free(v->value);
    v->value = copy;
    return 0;
}

int64_t
velo_apps_shell_var_push(int64_t scope, const char *name, const char *value)
{
    scope_t *s = scope_at(scope);
    scope_var_t *v = s != NULL ? var_entry(s, name) : NULL;
    scope_save_t *sv = v != NULL ? calloc(1, sizeof(*sv)) : NULL;
    if (sv != NULL) {
        sv->name = text_copy(name);
        sv->value = v->value != NULL ? text_copy(v->value) : NULL;
        sv->exported = v->exported;
    }
    if (sv == NULL || sv->name == NULL ||
        (v->value != NULL && sv->value == NULL)) {
        if (sv != NULL) {
            free(sv->name);
            free(sv->value);
            free(sv);
        }
        /* An empty record, so that the matching pop still pops one. */
        sv = s != NULL ? calloc(1, sizeof(*sv)) : NULL;
        if (sv != NULL) {
            sv->next = s->saves;
            s->saves = sv;
        }
        return VELO_APPS_SHELL_VAR_TOO_LONG;
    }
    sv->next = s->saves;
    s->saves = sv;
    int64_t rc = velo_apps_shell_var_set(scope, name, value);
    if (rc == 0) {
        v->exported = true;
    }
    return rc;
}

void
velo_apps_shell_var_pop(int64_t scope, int64_t count)
{
    scope_t *s = scope_at(scope);
    for (int64_t i = 0; s != NULL && i < count && s->saves != NULL; i++) {
        scope_save_t *sv = s->saves;
        s->saves = sv->next;
        scope_var_t *v = sv->name != NULL ? var_find(s, sv->name) : NULL;
        if (v != NULL) {
            free(v->value);
            v->value = sv->value;
            v->exported = sv->exported;
            sv->value = NULL;
        }
        free(sv->name);
        free(sv->value);
        free(sv);
    }
}

int64_t
velo_apps_shell_var_unset(int64_t scope, const char *name)
{
    scope_t *s = scope_at(scope);
    scope_var_t *v = s != NULL ? var_find(s, name) : NULL;
    if (v == NULL) {
        return 0;
    }
    if (v->readonly) {
        return VELO_APPS_SHELL_VAR_READONLY;
    }
    free(v->value);
    v->value = NULL;
    v->exported = false;
    return 0;
}

int64_t
velo_apps_shell_var_mark(int64_t scope, const char *name, int64_t flag)
{
    scope_t *s = scope_at(scope);
    scope_var_t *v = s != NULL ? var_entry(s, name) : NULL;
    if (v == NULL) {
        return VELO_APPS_SHELL_VAR_TOO_LONG;
    }
    if (flag == VELO_APPS_SHELL_MARK_EXPORT) {
        v->exported = true;
    } else {
        v->readonly = true;
    }
    return 0;
}

int64_t
velo_apps_shell_func_unset(int64_t scope, const char *name)
{
    scope_t *s = scope_at(scope);
    if (s == NULL) {
        return 0;
    }
    for (scope_func_t **at = &s->funcs; *at != NULL; at = &(*at)->next) {
        if (strcmp((*at)->name, name) == 0) {
            scope_func_t *f = *at;
            *at = f->next;
            free(f->name);
            free(f->body);
            free(f);
            break;
        }
    }
    return 0;
}

/* Appends @p text to the scope's listing; false out of memory. */
static bool
listing_add(scope_t *s, size_t *len, size_t *cap, const char *text, size_t n)
{
    if (*len + n + 1 > *cap) {
        size_t grown_cap = (*len + n + 1) * 2;
        char *grown = realloc(s->listing, grown_cap);
        if (grown == NULL) {
            return false;
        }
        s->listing = grown;
        *cap = grown_cap;
    }
    memcpy(s->listing + *len, text, n);
    *len += n;
    s->listing[*len] = '\0';
    return true;
}

const char *
velo_apps_shell_var_list(int64_t scope, int64_t flag)
{
    scope_t *s = scope_at(scope);
    if (s == NULL) {
        return "";
    }
    const char *verb =
        flag == VELO_APPS_SHELL_MARK_EXPORT ? "export " : "readonly ";
    size_t len = 0;
    size_t cap = 0;
    bool ok = listing_add(s, &len, &cap, "", 0);
    /* Sorted by name, as sh lists them; a pass per name does for a script. */
    const char *last = NULL;
    while (ok) {
        const scope_var_t *best = NULL;
        for (const scope_var_t *v = s->vars; v != NULL; v = v->next) {
            bool marked =
                flag == VELO_APPS_SHELL_MARK_EXPORT ? v->exported : v->readonly;
            if (marked && (last == NULL || strcmp(v->name, last) > 0) &&
                (best == NULL || strcmp(v->name, best->name) < 0)) {
                best = v;
            }
        }
        if (best == NULL) {
            break;
        }
        last = best->name;
        ok = listing_add(s, &len, &cap, verb, strlen(verb)) &&
             listing_add(s, &len, &cap, best->name, strlen(best->name));
        if (ok && best->value != NULL) {
            ok = listing_add(s, &len, &cap, "='", 2);
            for (const char *c = best->value; ok && *c != '\0'; c++) {
                ok = *c == '\'' ? listing_add(s, &len, &cap, "'\\''", 4)
                                : listing_add(s, &len, &cap, c, 1);
            }
            ok = ok && listing_add(s, &len, &cap, "'", 1);
        }
        ok = ok && listing_add(s, &len, &cap, "\n", 1);
    }
    return ok ? s->listing : "";
}

int64_t
velo_apps_shell_spawn_env(int64_t scope, int64_t id)
{
    const scope_t *s = scope_at(scope);
    if (s == NULL) {
        return -1;
    }
    int64_t rc = velo_subprocess_env(id, "");
    for (const scope_var_t *v = s->vars; v != NULL && rc == 0; v = v->next) {
        if (!v->exported || v->value == NULL) {
            continue;
        }
        size_t n = strlen(v->name) + strlen(v->value) + 2;
        char *entry = malloc(n);
        if (entry == NULL) {
            return -1;
        }
        (void)snprintf(entry, n, "%s=%s", v->name, v->value);
        rc = velo_subprocess_env(id, entry);
        free(entry);
    }
    return rc;
}

int64_t
velo_apps_shell_arg_count(int64_t scope)
{
    const scope_t *s = scope_at(scope);
    return s != NULL ? (int64_t)s->args.count : 0;
}

const char *
velo_apps_shell_arg(int64_t scope, int64_t i)
{
    const scope_t *s = scope_at(scope);
    if (i == 0) {
        /* Set once, by a script's start, before any job can run. */
        table_lock();
        const char *name = g_name != NULL ? g_name : "vsh";
        table_unlock();
        return name;
    }
    if (s == NULL || i < 1 || (uint64_t)i > s->args.count) {
        return "";
    }
    return s->args.words[i - 1];
}

int64_t
velo_apps_shell_args_push(int64_t scope, const char *word)
{
    scope_t *s = scope_at(scope);
    return s != NULL && words_push(&s->pending, word) ? 0 : -1;
}

int64_t
velo_apps_shell_args_enter(int64_t scope)
{
    scope_t *s = scope_at(scope);
    if (s == NULL || s->depth >= VELO_APPS_SHELL_DEPTH_MAX) {
        if (s != NULL) {
            words_clear(&s->pending);
        }
        return -1;
    }
    scope_frame_t *fr = calloc(1, sizeof(*fr));
    if (fr == NULL) {
        words_clear(&s->pending);
        return -1;
    }
    fr->args = s->args;
    fr->next = s->frames;
    s->frames = fr;
    s->args = s->pending;
    memset(&s->pending, 0, sizeof(s->pending));
    s->depth++;
    return 0;
}

void
velo_apps_shell_args_leave(int64_t scope)
{
    scope_t *s = scope_at(scope);
    if (s == NULL || s->frames == NULL) {
        return;
    }
    scope_frame_t *fr = s->frames;
    s->frames = fr->next;
    words_clear(&s->args);
    s->args = fr->args;
    free(fr);
    s->depth--;
}

int64_t
velo_apps_shell_args_replace(int64_t scope)
{
    scope_t *s = scope_at(scope);
    if (s == NULL) {
        return -1;
    }
    words_clear(&s->args);
    s->args = s->pending;
    memset(&s->pending, 0, sizeof(s->pending));
    return 0;
}

int64_t
velo_apps_shell_args_shift(int64_t scope, int64_t n)
{
    scope_t *s = scope_at(scope);
    if (s == NULL || n < 0 || (uint64_t)n > s->args.count) {
        return 1;
    }
    for (int64_t i = 0; i < n; i++) {
        free(s->args.words[i]);
    }
    memmove((void *)s->args.words, (void *)(s->args.words + n),
            (s->args.count - (size_t)n) * sizeof(*s->args.words));
    s->args.count -= (size_t)n;
    return 0;
}

int64_t
velo_apps_shell_func_set(int64_t scope, const char *name, const char *body)
{
    scope_t *s = scope_at(scope);
    if (s == NULL) {
        return -1;
    }
    char *copy = text_copy(body);
    if (copy == NULL) {
        return -1;
    }
    scope_func_t *f = func_find(s, name);
    if (f == NULL) {
        f = calloc(1, sizeof(*f));
        char *key = f != NULL ? text_copy(name) : NULL;
        if (key == NULL) {
            free(f);
            free(copy);
            return -1;
        }
        f->name = key;
        f->next = s->funcs;
        s->funcs = f;
    }
    free(f->body);
    f->body = copy;
    return 0;
}

int64_t
velo_apps_shell_func_has(int64_t scope, const char *name)
{
    const scope_t *s = scope_at(scope);
    return s != NULL && func_find(s, name) != NULL;
}

const char *
velo_apps_shell_func_body(int64_t scope, const char *name)
{
    const scope_t *s = scope_at(scope);
    const scope_func_t *f = s != NULL ? func_find(s, name) : NULL;
    return f != NULL ? f->body : "";
}

int64_t
velo_apps_shell_pipefail(int64_t scope)
{
    const scope_t *s = scope_at(scope);
    return s != NULL && s->pipefail;
}

void
velo_apps_shell_set_pipefail(int64_t scope, int64_t on)
{
    scope_t *s = scope_at(scope);
    if (s != NULL) {
        s->pipefail = on != 0;
    }
}

int64_t
velo_apps_shell_last_job(int64_t scope)
{
    const scope_t *s = scope_at(scope);
    return s != NULL ? s->last_job : -1;
}

void
velo_apps_shell_set_last_job(int64_t scope, int64_t job)
{
    scope_t *s = scope_at(scope);
    if (s != NULL) {
        s->last_job = job;
    }
}

int64_t
velo_apps_shell_subst_status(int64_t scope)
{
    const scope_t *s = scope_at(scope);
    return s != NULL ? s->subst_status : 0;
}

void
velo_apps_shell_set_subst_status(int64_t scope, int64_t status)
{
    scope_t *s = scope_at(scope);
    if (s != NULL) {
        s->subst_status = status;
    }
}

/* ---- walks ---- */

int64_t
velo_apps_shell_walk_new(void)
{
    int64_t handle = -1;
    table_lock();
    size_t i = 0;
    while (i < g_nwalks && g_walks[i].used) {
        i++;
    }
    if (i == g_nwalks) {
        size_t cap = g_nwalks != 0 ? g_nwalks * 2 : 8;
        walk_t *grown = realloc(g_walks, cap * sizeof(*grown));
        if (grown != NULL) {
            memset(grown + g_nwalks, 0, (cap - g_nwalks) * sizeof(*grown));
            g_walks = grown;
            g_nwalks = cap;
        }
    }
    if (i < g_nwalks) {
        memset(&g_walks[i], 0, sizeof(g_walks[i]));
        g_walks[i].used = true;
        handle = (int64_t)i;
    }
    table_unlock();
    return handle;
}

void
velo_apps_shell_walk_free(int64_t walk)
{
    walk_depth_t *depths = NULL;
    size_t n = 0;
    table_lock();
    if (walk >= 0 && (uint64_t)walk < g_nwalks && g_walks[walk].used) {
        depths = g_walks[walk].depths;
        n = g_walks[walk].ndepths;
        memset(&g_walks[walk], 0, sizeof(g_walks[walk]));
    }
    table_unlock();
    for (size_t i = 0; i < n; i++) {
        words_clear(&depths[i].words);
        free(depths[i].case_word);
    }
    free(depths);
}

/* Depth @p depth of @p walk, grown to it; NULL out of memory. The walk is its
 * own task's, so only the table's growth takes the lock. */
static walk_depth_t *
walk_at(int64_t walk, int64_t depth)
{
    walk_depth_t *d = NULL;
    table_lock();
    if (walk >= 0 && (uint64_t)walk < g_nwalks && g_walks[walk].used &&
        depth >= 0) {
        walk_t *w = &g_walks[walk];
        if ((uint64_t)depth >= w->ndepths) {
            size_t n = (size_t)depth + 1;
            walk_depth_t *grown = realloc(w->depths, n * sizeof(*grown));
            if (grown != NULL) {
                memset(grown + w->ndepths, 0,
                       (n - w->ndepths) * sizeof(*grown));
                w->depths = grown;
                w->ndepths = n;
            }
        }
        if ((uint64_t)depth < w->ndepths) {
            d = &w->depths[depth];
        }
    }
    table_unlock();
    return d;
}

int64_t
velo_apps_shell_for_begin(int64_t walk, int64_t depth)
{
    walk_depth_t *d = walk_at(walk, depth);
    if (d == NULL) {
        return -1;
    }
    words_clear(&d->words);
    d->next = 0;
    return 0;
}

int64_t
velo_apps_shell_for_push(int64_t walk, int64_t depth, const char *word)
{
    walk_depth_t *d = walk_at(walk, depth);
    return d != NULL && words_push(&d->words, word) ? 0 : -1;
}

int64_t
velo_apps_shell_for_next(int64_t walk, int64_t depth, int64_t scope,
                         const char *name)
{
    walk_depth_t *d = walk_at(walk, depth);
    if (d == NULL || d->next >= d->words.count) {
        return 0;
    }
    int64_t rc = velo_apps_shell_var_set(scope, name, d->words.words[d->next]);
    if (rc != 0) {
        return rc;
    }
    d->next++;
    return 1;
}

int64_t
velo_apps_shell_case_set(int64_t walk, int64_t depth, const char *word)
{
    walk_depth_t *d = walk_at(walk, depth);
    char *copy = d != NULL ? text_copy(word) : NULL;
    if (copy == NULL) {
        return -1;
    }
    free(d->case_word);
    d->case_word = copy;
    return 0;
}

const char *
velo_apps_shell_case_word(int64_t walk, int64_t depth)
{
    const walk_depth_t *d = walk_at(walk, depth);
    return d != NULL && d->case_word != NULL ? d->case_word : "";
}

/* ---- jobs ---- */

/* The job of the line each REPL depth is running, 0 for none, and whether
 * `bg` let it go on while the prompt above it reads. The REPL's task writes
 * them; `fg`, `bg`, `%%` and a line `bg` sent on read them from line tasks on
 * other scheduler threads. */
static _Atomic int64_t g_line_job[VELO_APPS_SHELL_DEPTH_MAX];
static atomic_bool g_line_bg[VELO_APPS_SHELL_DEPTH_MAX];
static _Atomic int64_t g_fg_request;

/* True while a REPL frame holds job @p id as its stopped line. */
static bool
line_holds(int64_t id)
{
    for (size_t d = 0; d < VELO_APPS_SHELL_DEPTH_MAX; d++) {
        if (atomic_load(&g_line_job[d]) == id) {
            return true;
        }
    }
    return false;
}

/* The queue's doorbell: a byte per job submitted, read by the task that starts
 * them; closing it is that task's EOF. -1 while no run takes jobs. */
static int g_bell = -1;

int64_t
velo_apps_shell_jobs_open(void)
{
    int ends[2];
    if (velo_ipc_pair(ends) != 0) {
        return -1;
    }
    int64_t id = velo_subprocess_new();
    if (id < 0 ||
        velo_subprocess_adopt(id, VELO_LAUNCHER_SLOT_REPLY, ends[0]) != 0) {
        velo_ipc_close(ends[0]);
        velo_ipc_close(ends[1]);
        velo_subprocess_free(id);
        return -1;
    }
    velo_ipc_set_nonblocking(ends[1]);
    table_lock();
    int old = g_bell;
    g_bell = ends[1];
    table_unlock();
    velo_ipc_close(old);
    return id;
}

void
velo_apps_shell_jobs_close(void)
{
    table_lock();
    int bell = g_bell;
    g_bell = -1;
    table_unlock();
    velo_ipc_close(bell);
    /* What never started is the run's to free; a started job frees its own
     * scope as it ends, cancelled or not. */
    for (;;) {
        int64_t scope = -1;
        char *text = NULL;
        table_lock();
        for (size_t i = 1; i < g_njobs && scope < 0; i++) {
            if (g_jobs[i].used && !g_jobs[i].started) {
                scope = g_jobs[i].scope;
                text = g_jobs[i].text;
                memset(&g_jobs[i], 0, sizeof(g_jobs[i]));
            }
        }
        table_unlock();
        if (scope < 0) {
            break;
        }
        free(text);
        velo_apps_shell_scope_free(scope);
    }
}

void
velo_apps_shell_jobs_end(void)
{
    table_lock();
    for (size_t i = 1; i < g_njobs; i++) {
        if (g_jobs[i].used && g_jobs[i].started && !g_jobs[i].done) {
            g_jobs[i].done = true;
            g_jobs[i].status = VELO_APPS_SHELL_JOB_STOPPED;
        }
    }
    table_unlock();
}

int64_t
velo_apps_shell_job_submit(const char *text, int64_t scope, int64_t prior)
{
    char *copy = text_copy(text);
    if (copy == NULL) {
        return -1;
    }
    int64_t id = -1;
    int bell = -1;
    table_lock();
    size_t i = 1;
    while (i < g_njobs && g_jobs[i].used) {
        i++;
    }
    if (i >= g_njobs) {
        size_t cap = g_njobs < 8 ? 8 : g_njobs * 2;
        job_t *grown = realloc(g_jobs, cap * sizeof(*grown));
        if (grown != NULL) {
            memset(grown + g_njobs, 0, (cap - g_njobs) * sizeof(*grown));
            g_jobs = grown;
            g_njobs = cap;
        }
    }
    if (i < g_njobs && g_bell >= 0) {
        /* Before the doorbell: the job's stages read the tag when they start.
         */
        if (scope >= 0 && (uint64_t)scope < g_nscopes &&
            g_scopes[scope] != NULL) {
            g_scopes[scope]->job = (int64_t)i;
        }
        g_jobs[i] = (job_t){true,  false, false, 0,     copy, scope,
                            prior, 0,     false, false, -1};
        id = (int64_t)i;
        if (id > g_job_high) {
            g_job_high = id;
        }
        copy = NULL;
        bell = g_bell;
    }
    if (bell >= 0) {
        /* Non-blocking: a full doorbell already has a wake pending, and the
         * reader takes every queued job at each. */
        uint32_t sent = 0;
        (void)velo_ipc_write_once(bell, "j", 1, &sent);
    }
    table_unlock();
    free(copy);
    return id;
}

int64_t
velo_apps_shell_job_high_water(void)
{
    table_lock();
    int64_t high = g_job_high;
    table_unlock();
    return high;
}

int64_t
velo_apps_shell_job_take(void)
{
    int64_t id = 0;
    table_lock();
    for (size_t i = 1; i < g_njobs; i++) {
        if (g_jobs[i].used && !g_jobs[i].started) {
            g_jobs[i].started = true;
            id = (int64_t)i;
            break;
        }
    }
    table_unlock();
    return id;
}

/* Job @p id, or NULL; under the lock. */
static job_t *
job_at(int64_t id)
{
    return id > 0 && (uint64_t)id < g_njobs && g_jobs[id].used ? &g_jobs[id]
                                                               : NULL;
}

const char *
velo_apps_shell_job_text(int64_t id)
{
    table_lock();
    const job_t *j = job_at(id);
    const char *text = j != NULL && j->text != NULL ? j->text : "";
    table_unlock();
    return text;
}

int64_t
velo_apps_shell_job_scope(int64_t id)
{
    table_lock();
    const job_t *j = job_at(id);
    int64_t scope = j != NULL ? j->scope : -1;
    table_unlock();
    return scope;
}

int64_t
velo_apps_shell_job_prior(int64_t id)
{
    table_lock();
    const job_t *j = job_at(id);
    int64_t prior = j != NULL ? j->prior : 0;
    table_unlock();
    return prior;
}

void
velo_apps_shell_job_done(int64_t id, int64_t status)
{
    table_lock();
    job_t *j = job_at(id);
    if (j != NULL) {
        /* The text stays, for `jobs` and the prompt's report. */
        j->done = true;
        j->stopped = false;
        j->status = status;
    }
    table_unlock();
}

int64_t
velo_apps_shell_job_status(int64_t id)
{
    int64_t status = VELO_APPS_SHELL_JOB_UNKNOWN;
    table_lock();
    const job_t *j = job_at(id);
    if (j != NULL) {
        status = j->done ? j->status : VELO_APPS_SHELL_JOB_RUNNING;
    }
    table_unlock();
    return status;
}

void
velo_apps_shell_job_forget(int64_t id)
{
    if (id > 0 && line_holds(id)) {
        return; /* a REPL frame's line: line_release forgets it */
    }
    char *text = NULL;
    table_lock();
    job_t *j = job_at(id);
    if (j != NULL) {
        text = j->text;
        memset(j, 0, sizeof(*j));
    }
    table_unlock();
    free(text);
}

int64_t
velo_apps_shell_job_kill(int64_t id, int64_t sig)
{
    int64_t found = 0;
    table_lock();
    job_t *j = job_at(id);
    if (j != NULL) {
        found = 1;
        if (!j->done && sig > 0 && j->signal == 0) {
            j->signal = sig;
        }
    }
    table_unlock();
    return found;
}

int64_t
velo_apps_shell_job_signal(int64_t id)
{
    int64_t sig = 0;
    table_lock();
    const job_t *j = job_at(id);
    if (j != NULL && !j->done) {
        sig = j->signal;
    }
    table_unlock();
    return sig;
}

/* ---- REPL lines as jobs (job control) ---- */

int64_t
velo_apps_shell_job_adopt(const char *text, int64_t depth)
{
    if (depth < 0 || depth >= (int64_t)VELO_APPS_SHELL_DEPTH_MAX - 1) {
        return -1;
    }
    char *copy = text_copy(text);
    if (copy == NULL) {
        return -1;
    }
    int64_t id = -1;
    table_lock();
    size_t i = 1;
    while (i < g_njobs && g_jobs[i].used) {
        i++;
    }
    if (i >= g_njobs) {
        size_t cap = g_njobs < 8 ? 8 : g_njobs * 2;
        job_t *grown = realloc(g_jobs, cap * sizeof(*grown));
        if (grown != NULL) {
            memset(grown + g_njobs, 0, (cap - g_njobs) * sizeof(*grown));
            g_jobs = grown;
            g_njobs = cap;
        }
    }
    if (i < g_njobs) {
        g_jobs[i] = (job_t){true, true, false, 0,     copy,      -1,
                            0,    0,    true,  false, (int)depth};
        id = (int64_t)i;
        copy = NULL;
    }
    table_unlock();
    free(copy);
    if (id > 0) {
        atomic_store(&g_line_bg[depth], false);
        atomic_store(&g_line_job[depth], id);
    }
    return id;
}

int64_t
velo_apps_shell_job_state(int64_t id)
{
    int64_t state = VELO_APPS_SHELL_JOB_NONE;
    table_lock();
    const job_t *j = job_at(id);
    if (j != NULL) {
        state = j->done      ? VELO_APPS_SHELL_JOB_ENDED
                : j->stopped ? VELO_APPS_SHELL_JOB_HALTED
                             : VELO_APPS_SHELL_JOB_ACTIVE;
    }
    table_unlock();
    return state;
}

void
velo_apps_shell_job_set_stopped(int64_t id, int64_t on)
{
    table_lock();
    job_t *j = job_at(id);
    if (j != NULL && !j->done) {
        j->stopped = on != 0;
    }
    table_unlock();
}

int64_t
velo_apps_shell_job_depth(int64_t id)
{
    table_lock();
    const job_t *j = job_at(id);
    int64_t depth = j != NULL ? j->depth : -1;
    table_unlock();
    return depth;
}

int64_t
velo_apps_shell_job_reported(int64_t id)
{
    table_lock();
    const job_t *j = job_at(id);
    int64_t reported = j == NULL || j->reported;
    table_unlock();
    return reported;
}

void
velo_apps_shell_job_set_reported(int64_t id)
{
    table_lock();
    job_t *j = job_at(id);
    if (j != NULL) {
        j->reported = true;
    }
    table_unlock();
}

int64_t
velo_apps_shell_line_top(void)
{
    for (size_t d = VELO_APPS_SHELL_DEPTH_MAX; d > 0; d--) {
        int64_t id = atomic_load(&g_line_job[d - 1]);
        if (id != 0) {
            return id;
        }
    }
    return 0;
}

int64_t
velo_apps_shell_line_job(int64_t depth)
{
    return depth >= 0 && depth < (int64_t)VELO_APPS_SHELL_DEPTH_MAX
               ? atomic_load(&g_line_job[depth])
               : 0;
}

void
velo_apps_shell_line_background(int64_t depth, int64_t on)
{
    if (depth >= 0 && depth < (int64_t)VELO_APPS_SHELL_DEPTH_MAX) {
        atomic_store(&g_line_bg[depth], on != 0);
    }
}

void
velo_apps_shell_line_ended(int64_t depth, int64_t status, int64_t exited)
{
    bool in_range = depth >= 0 && depth < (int64_t)VELO_APPS_SHELL_DEPTH_MAX;
    int64_t job = in_range ? atomic_load(&g_line_job[depth]) : 0;
    if (job != 0 && atomic_load(&g_line_bg[depth])) {
        /* A line `bg` sent on: its end is a job's, not the session's. */
        velo_apps_shell_job_done(job, status);
        return;
    }
    velo_apps_shell_note_status(status);
    if (exited != 0) {
        velo_apps_shell_note_exit();
    }
}

void
velo_apps_shell_line_faulted(int64_t depth)
{
    bool in_range = depth >= 0 && depth < (int64_t)VELO_APPS_SHELL_DEPTH_MAX;
    int64_t job = in_range ? atomic_load(&g_line_job[depth]) : 0;
    if (job != 0 && atomic_load(&g_line_bg[depth]) &&
        velo_apps_shell_job_state(job) != VELO_APPS_SHELL_JOB_ENDED) {
        velo_apps_shell_job_done(job, VELO_APPS_SHELL_LINE_FAULTED);
    }
}

void
velo_apps_shell_line_release(int64_t depth)
{
    if (depth < 0 || depth >= (int64_t)VELO_APPS_SHELL_DEPTH_MAX ||
        atomic_load(&g_line_job[depth]) == 0) {
        return;
    }
    int64_t id = atomic_exchange(&g_line_job[depth], 0);
    atomic_store(&g_line_bg[depth], false);
    table_lock();
    job_t *j = job_at(id);
    bool keep = j != NULL && j->done && !j->reported;
    table_unlock();
    if (!keep) {
        velo_apps_shell_job_forget(id);
    }
}

void
velo_apps_shell_fg_request(int64_t id)
{
    atomic_store(&g_fg_request, id);
}

int64_t
velo_apps_shell_take_fg(int64_t id)
{
    int64_t want = id;
    return id != 0 && atomic_compare_exchange_strong(&g_fg_request, &want, 0)
               ? 1
               : 0;
}

int64_t
velo_apps_shell_scope_job(int64_t scope)
{
    const scope_t *s = scope_at(scope);
    return s != NULL ? s->job : 0;
}

int64_t
velo_apps_shell_job_next(int64_t after)
{
    int64_t id = 0;
    table_lock();
    for (size_t i = after > 0 ? (size_t)after + 1 : 1; i < g_njobs; i++) {
        if (g_jobs[i].used) {
            id = (int64_t)i;
            break;
        }
    }
    table_unlock();
    return id;
}

/* ---- test's file operators ---- */

/* `-r`, `-w` or `-x` of an existing path, outside a file root, resolved
 * against the session's cwd. */
static int64_t
scope_access(const char *path, char op)
{
    velo_session_path_t sp;
    bool ready = velo_session_path_begin(&sp, NULL, path, 0) == VELO_SUCCESS;
#if defined(_WIN32)
    int mode = op == 'r' ? 4 : (op == 'w' ? 2 : 0);
    int64_t ok = ready && _access(sp.path, mode) == 0;
#else
    int mode = op == 'r' ? R_OK : (op == 'w' ? W_OK : X_OK);
    int64_t ok = ready && faccessat(sp.dirfd, sp.path, mode, 0) == 0;
#endif
    velo_session_path_end(&sp);
    return ok;
}

/* `-h`, `-L`, `-p`, `-S`, `-b` and `-c`: what no file root can be asked, so
 * false under one, and false on Windows, which has none of them. */
static int64_t
scope_kind(const char *path, char op)
{
#if defined(_WIN32)
    (void)path;
    (void)op;
    return 0;
#else
    if (velo_file_root_active()) {
        return 0;
    }
    struct stat st;
    velo_session_path_t sp;
    bool seen = velo_session_path_begin(&sp, NULL, path, 0) == VELO_SUCCESS &&
                fstatat(sp.dirfd, sp.path, &st, AT_SYMLINK_NOFOLLOW) == 0;
    bool link = seen && S_ISLNK(st.st_mode);
    if (link && op != 'h' && op != 'L') {
        seen = fstatat(sp.dirfd, sp.path, &st, 0) == 0;
    }
    velo_session_path_end(&sp);
    if (op == 'h' || op == 'L') {
        return link;
    }
    if (!seen) {
        return 0;
    }
    switch (op) {
    case 'p':
        return S_ISFIFO(st.st_mode);
    case 'S':
        return S_ISSOCK(st.st_mode);
    case 'b':
        return S_ISBLK(st.st_mode);
    case 'c':
        return S_ISCHR(st.st_mode);
    default:
        return 0;
    }
#endif
}

int64_t
velo_apps_shell_file_test(const char *op, const char *path)
{
    velo_file_info_t info;
    if (path[0] == '\0' || velo_file_stat_rooted(path, &info) != VELO_SUCCESS) {
        return 0;
    }
    switch (op[0]) {
    case 'e':
        return info.exists;
    case 'f':
        return info.is_file;
    case 'd':
        return info.is_dir;
    case 's':
        return info.exists && (info.is_dir || info.size > 0);
    case 'r':
    case 'w':
    case 'x':
        if (!info.exists) {
            return 0;
        }
        if (velo_file_root_active()) {
            return op[0] != 'x' || info.is_dir;
        }
        return scope_access(path, op[0]);
    default:
        return scope_kind(path, op[0]);
    }
}
