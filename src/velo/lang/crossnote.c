/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/* The refusal wording of crossnote.h: one copy, linked into the VM and into
 * every emitted program (libvelo_lang_rt). */

#include "velo/lang/crossnote.h"

#include <stdio.h>
#include <string.h>

void
velo_lang_cross_leaf(velo_lang_cross_walk_t *w, const char *leaf)
{
    if (w->leaf == NULL) {
        w->leaf = leaf;
        w->path_len = 0;
        w->path_cut = false;
        w->path[0] = '\0';
        w->note.what[0] = '\0';
    }
}

/* Prepend one path segment: a field name is joined to what follows by '.',
 * except before a container frame ("xs" + "[]" -> "xs[]"). A segment that
 * does not fit marks the path CUT and no outer segment is added. */
static void
velo_lang_cross_prepend(velo_lang_cross_walk_t *w, const char *seg, size_t slen)
{
    if (w->path_cut) {
        return;
    }
    size_t need = slen + (w->path_len > 0 && w->path[0] != '[' ? 1 : 0);
    if (need > sizeof(w->path) - 1 - w->path_len) {
        w->path_cut = true;
        return;
    }
    memmove(w->path + need, w->path, w->path_len + 1);
    memcpy(w->path, seg, slen);
    if (need > slen) {
        w->path[slen] = '.';
    }
    w->path_len += need;
}

void
velo_lang_cross_container(velo_lang_cross_walk_t *w)
{
    if (w->leaf != NULL && w->note.what[0] == '\0') {
        velo_lang_cross_prepend(w, "[]", 2);
    }
}

void
velo_lang_cross_close(velo_lang_cross_walk_t *w, const char *proto, size_t plen,
                      const char *impl, size_t ilen)
{
    if (w->leaf == NULL || w->note.what[0] != '\0') {
        return;
    }
    int pl = (int)(plen > 8 ? 8 : plen);
    int il = (int)(ilen > 8 ? 8 : ilen);
    const char *cut = w->path_cut ? ".<..>" : "";
    const char *sep =
        w->path_len == 0 || (w->path_cut && w->path[0] == '[') ? "" : ".";
    snprintf(w->note.what, sizeof(w->note.what),
             "protocol %.*s holds a %s at %.*s%s%s%s", pl, proto, w->leaf, il,
             impl, cut, sep, w->path);
}

void
velo_lang_cross_unwind(velo_lang_cross_walk_t *w, const char *fname,
                       size_t flen, const char *impl, size_t ilen,
                       const char *proto, size_t plen)
{
    if (w->leaf == NULL || w->note.what[0] != '\0') {
        return;
    }
    velo_lang_cross_prepend(w, fname, flen);
    if (proto != NULL) {
        velo_lang_cross_close(w, proto, plen, impl, ilen);
    }
}

void
velo_lang_cross_refusal_msg(char *msg, size_t cap, const char *edge,
                            const char *what)
{
    snprintf(msg, cap, "cannot cross the %s: %s (open set)", edge, what);
}

void
velo_lang_deepcopy_refusal_msg(char *msg, size_t cap, const char *what)
{
    snprintf(msg, cap, "cannot deep-copy: %s (open set)", what);
}
