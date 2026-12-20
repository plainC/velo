/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file world_internal.h
 * @brief The seam between a World's journal (world.c) and its file overlay
 *        (world_fs.c), and the overlay entries the `velo_file_*` path
 *        functions hand a World's operation to (file_session.c,
 *        file_mutate.c, file_query.c). Private to src/velo/core.
 */
#ifndef VELO_CORE_WORLD_INTERNAL_H
#define VELO_CORE_WORLD_INTERNAL_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/core/sync.h" /* velo_mutex_t */
#include "velo/file.h"
#include "velo/session.h" /* velo_session_cwd_t */
#include "velo/types.h"
#include "velo/world.h"

/** What the World did at one absolute path (world_fs.c's table). */
typedef enum world_state {
    ROW_NONE,       /**< no row: the lower layer shows through */
    ROW_UPPER_FILE, /**< the content is the upper copy */
    ROW_UPPER_DIR,  /**< a directory the World made, none below it */
    ROW_OPAQUE_DIR, /**< made where a lower one was removed: it stays hidden */
    ROW_WHITEOUT    /**< removed: the lower one is hidden */
} world_state_t;

typedef struct world_row {
    char *key; /* NULL: never used; ROW_TOMB (world_fs.c): removed */
    world_state_t state;
} world_row_t;

typedef struct world_entry {
    velo_world_kind_t kind;
    char *what; /* REFUSED: the capability's name; "" otherwise */
    char *path; /* as the program named it (REFUSED: the effect) */
    char *to;   /* RENAME: the destination as named; "" otherwise */
    char *key;  /* the coalescing key: the absolute path, or `path` */
} world_entry_t;

struct velo_world {
    atomic_uint refs;
    velo_mutex_t *lock; /* everything below */
    bool discarded;
    world_entry_t *entries;
    size_t count;
    size_t cap;
    /* The overlay: NULL until the first write. */
    char *upper;
    world_row_t *rows; /* open addressing, a power-of-two capacity */
    size_t rows_cap;
    size_t rows_used; /* live and removed slots */
    size_t rows_live;
    struct velo_world *uppers_next; /* the live-uppers list (world.c) */
    struct velo_world *uppers_prev;
};

/* ---- world.c, for world_fs.c (the lock held) ---- */

/** Journals @p kind for @p key (one entry per kind and key: a repeat keeps
 *  its place); @p named and @p to are as the program named them. */
void velo_world_journal_locked(velo_world_t *w, velo_world_kind_t kind,
                               const char *named, const char *to,
                               const char *key);

/** velo_world_refuse with the lock held. */
void velo_world_refuse_locked(velo_world_t *w, velo_world_cap_t cap,
                              const char *verb, const char *object);

/** True once process exit removed the upper trees: no new one is made. */
bool velo_world_exited(void);

/** Removes an upper tree (malloc'd; freed; NULL is none): world_fs.c's
 *  remover. */
typedef void (*velo_world_upper_remove_fn)(char *upper);

/** Records that @p w now has an upper directory, so process exit removes it
 *  if the World is still alive then; false once the exit walk ran (the
 *  caller removes the directory itself). The first call installs @p remove
 *  as the one teardown every upper goes through (the World's release, its
 *  discard, the exit walk), so a program whose Worlds never write links
 *  none of the overlay. */
bool velo_world_upper_registered(velo_world_t *w,
                                 velo_world_upper_remove_fn remove);

/* ---- world_fs.c, for world.c ---- */

/** Frees the table (the lock held, or the World unreachable). */
void velo_world_rows_free(velo_world_t *w);

/** The size of the file at @p key as the World sees it, 0 for none. */
int64_t velo_world_fs_size_locked(velo_world_t *w, const char *key);

/** The World the running task is in, when its overlay serves the call: no
 *  --file-root is active (a root's view has no absolute text to key by, so
 *  a World there refuses every write instead). NULL otherwise. */
velo_world_t *velo_world_overlay(void);

/* ---- world_fs.c, for the velo_file_* path entries ----
 *
 * Each runs one operation of a World with no --file-root active: @p rec is
 * the cwd record its relative paths resolve against (NULL: acquired now),
 * and the answer is the one the real call would give in the World's view. */
velo_error_code_t velo_world_fs_reader_open(velo_world_t *w,
                                            velo_session_cwd_t *rec,
                                            velo_file_reader_t *reader,
                                            const char *path);
velo_error_code_t
velo_world_fs_writer_open(velo_world_t *w, velo_session_cwd_t *rec,
                          velo_file_writer_t *writer, const char *path,
                          velo_file_write_mode_t mode, int perm);
velo_error_code_t velo_world_fs_open_read_write(velo_world_t *w,
                                                velo_session_cwd_t *rec,
                                                const char *path, bool create,
                                                velo_file_write_mode_t mode,
                                                int perm, int *out_fd);
velo_error_code_t velo_world_fs_stat(velo_world_t *w, velo_session_cwd_t *rec,
                                     const char *path, velo_file_info_t *out);
bool velo_world_fs_is_symlink(velo_world_t *w, velo_session_cwd_t *rec,
                              const char *path);
velo_error_code_t velo_world_fs_meta(velo_world_t *w, velo_session_cwd_t *rec,
                                     const char *path, bool follow,
                                     velo_file_meta_t *out);
velo_error_code_t velo_world_fs_readdir(velo_world_t *w,
                                        velo_session_cwd_t *rec,
                                        const char *path,
                                        velo_dir_listing_t *out);
velo_error_code_t velo_world_fs_make_dir(velo_world_t *w,
                                         velo_session_cwd_t *rec,
                                         const char *path, bool parents,
                                         int perm);
velo_error_code_t velo_world_fs_remove_dir(velo_world_t *w,
                                           velo_session_cwd_t *rec,
                                           const char *path);
velo_error_code_t velo_world_fs_remove_file(velo_world_t *w,
                                            velo_session_cwd_t *rec,
                                            const char *path);
velo_error_code_t velo_world_fs_rename(velo_world_t *w, velo_session_cwd_t *rec,
                                       const char *src, const char *dst,
                                       bool *at_dst);
velo_error_code_t velo_world_fs_copy_file(velo_world_t *w,
                                          velo_session_cwd_t *rec,
                                          const char *src, const char *dst,
                                          bool *at_dst);
velo_error_code_t velo_world_fs_write_file(velo_world_t *w,
                                           velo_session_cwd_t *rec,
                                           const char *path, const void *bytes,
                                           size_t len, int perm, bool atomic);
velo_error_code_t velo_world_fs_append_file(velo_world_t *w,
                                            velo_session_cwd_t *rec,
                                            const char *path, const void *bytes,
                                            size_t len);

#endif /* VELO_CORE_WORLD_INTERNAL_H */
