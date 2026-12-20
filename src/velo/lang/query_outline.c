/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* --outline: every declaration's signature and docstring, no bodies. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/lang/query.h"

#include "query_internal.h"

/* The docstring's text: a lexeme carries its quotes. */
static void
doc_text(const char *doc, size_t n, const char **text, size_t *len)
{
    if (n >= 6 && memcmp(doc, "\"\"\"", 3) == 0) {
        doc += 3;
        n -= 6;
    }
    while (n != 0 && (*doc == '\n' || *doc == ' ')) {
        doc++;
        n--;
    }
    while (n != 0 && (doc[n - 1] == '\n' || doc[n - 1] == ' ')) {
        n--;
    }
    *text = doc;
    *len = n;
}

static void
print_doc(const char *doc, size_t n, const char *indent, FILE *out)
{
    const char *text;
    size_t len;
    doc_text(doc, n, &text, &len);
    /* The first paragraph: the rest of a docstring is the body's to tell, and
     * --slice and --json carry it. */
    for (size_t i = 0; i + 1 < len; i++) {
        if (text[i] == '\n' && text[i + 1] == '\n') {
            len = i;
            break;
        }
    }
    fprintf(out, "%s\"\"\"", indent);
    fwrite(text, 1, len, out);
    fputs("\"\"\"\n", out);
}

static void
print_item_text(q_item_t *it, FILE *out)
{
    const char *indent = it->owner != NULL ? "    " : "";
    if (it->decorators.n != 0) {
        const char *d = q_str_c(&it->decorators);
        while (*d != '\0') {
            const char *nl = strchr(d, '\n');
            size_t n = nl != NULL ? (size_t)(nl - d) : strlen(d);
            fprintf(out, "%s%.*s\n", indent, (int)n, d);
            d += n + (nl != NULL ? 1 : 0);
        }
    }
    fprintf(out, "%s%s  # %u", indent, q_str_c(&it->signature), it->line);
    if (it->inferred) {
        fputs(" inferred", out);
    }
    if (it->generated) {
        fputs(" generated", out);
    }
    if (it->unparsed) {
        fputs(" does not parse", out);
    }
    fputc('\n', out);
    if (it->doc != NULL) {
        char body[16];
        snprintf(body, sizeof body, "%s    ", indent);
        print_doc(it->doc, it->doc_len, body, out);
    }
}

static void
print_item_json(q_item_t *it, FILE *out)
{
    fputs("{\"kind\":", out);
    q_json_str(out, it->kind, strlen(it->kind));
    fputs(",\"name\":", out);
    q_json_str(out, it->name != NULL ? it->name : "", it->name_len);
    fputs(",\"owner\":", out);
    if (it->owner != NULL) {
        q_json_str(out, it->owner, it->owner_len);
    } else {
        fputs("null", out);
    }
    fprintf(out, ",\"line\":%u,\"signature\":", it->line);
    q_json_str(out, q_str_c(&it->signature), it->signature.n);
    fputs(",\"decorators\":", out);
    q_json_str(out, q_str_c(&it->decorators), it->decorators.n);
    fputs(",\"doc\":", out);
    if (it->doc != NULL) {
        const char *text;
        size_t len;
        doc_text(it->doc, it->doc_len, &text, &len);
        q_json_str(out, text, len);
    } else {
        fputs("null", out);
    }
    fprintf(out, ",\"generated\":%s,\"inferred\":%s,\"parsed\":%s}",
            it->generated ? "true" : "false", it->inferred ? "true" : "false",
            it->unparsed ? "false" : "true");
}

int
q_print_outline(q_session_t *s, bool json, FILE *out)
{
    const velo_ast_node_t *t = s->tree;
    if (json) {
        fputc('{', out);
        q_json_header(s, out);
        fputs("\"doc\":", out);
        if (t != NULL && t->doc != NULL) {
            const char *text;
            size_t len;
            doc_text(t->doc, t->doc_len, &text, &len);
            q_json_str(out, text, len);
        } else {
            fputs("null", out);
        }
        fputs(",\"decls\":[", out);
        for (size_t i = 0; i < s->nitems; i++) {
            if (i != 0) {
                fputc(',', out);
            }
            print_item_json(&s->items[i], out);
        }
        fputs("]}\n", out);
    } else {
        q_text_header(s, out);
        if (t != NULL && t->doc != NULL) {
            print_doc(t->doc, t->doc_len, "", out);
        }
        for (size_t i = 0; i < s->nitems; i++) {
            /* `A, B` is one source line and two members. */
            if (i == 0 || strcmp(s->items[i].kind, "member") != 0 ||
                s->items[i].line != s->items[i - 1].line) {
                print_item_text(&s->items[i], out);
            }
        }
    }
    return s->broken ? VELO_QUERY_EXIT_BROKEN : VELO_QUERY_EXIT_OK;
}
