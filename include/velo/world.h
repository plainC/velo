/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file world.h
 * @brief A World: a session in SIMULATE mode (docs/testing-dream.md 5.1),
 *        whose effects land in a journal instead of the world outside.
 *
 * A World is reached through a session (velo/session.h): a session made with
 * @ref velo_session_create_world carries one, and every task bound to that
 * session (a `with Domain(session=w.session)` block, every task it spawns,
 * an offload job one of them submits) runs in it. @ref velo_world_current
 * answers it; with no World alive anywhere that is one relaxed load and no
 * session is read, so a program that never makes a World pays nothing.
 *
 * THE CHECK SITS IN THE SHARED RUNTIME CALL. Each effect asks, beneath both
 * backends: the `velo_file_*` path entries, @ref velo_session_chdir, the
 * `velo_ipc_listen_*` and `velo_connect_create_*` calls and
 * `velo_subprocess_start`, and before each `@extern` call
 * (velo/lang/simlang.h). A file effect goes to the World's copy-on-write
 * OVERLAY (world_fs.c): the first write to a file copies it up into the
 * World's upper directory, made on that write beneath the system's
 * temporary directory; reads, stats and listings see the overlay; a remove
 * is a whiteout. The real files never change. Under an active --file-root
 * there is no overlay: every write is refused. An effect the World cannot
 * simulate is REFUSED: it fails with VELO_ERROR_FILE_SIMULATED (an ordinary
 * IoError, so the program's own error path runs) and leaves a REFUSED entry
 * in the journal.
 *
 * THE JOURNAL has one entry per kind and subject (DEC-TEST-24 (a)): a
 * repeated effect updates its entry in place and keeps its position.
 *
 * LIFETIME. Reference counted: its session holds one, its maker one.
 * @ref velo_world_discard forgets the journal and removes the upper
 * directory at once; the World refuses every write after it. The last
 * reference removes the upper directory too, and so does process exit for
 * a World still alive then. Any thread.
 */
#ifndef VELO_WORLD_H
#define VELO_WORLD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/types.h" /* velo_error_code_t */

typedef struct velo_world velo_world_t;

/** A journal entry's kind; the order is `sim.velo`'s `_effect_kind`. */
typedef enum velo_world_kind {
    VELO_WORLD_CHDIR,       /**< The session's cwd moved: @c path is the new
                                 one. */
    VELO_WORLD_REFUSED,     /**< Refused: @c what the capability, @c path the
                                 effect ("start gzip", "listen :8080"). */
    VELO_WORLD_FILE_WRITE,  /**< A file written (@c size its size now). */
    VELO_WORLD_FILE_REMOVE, /**< A file removed. */
    VELO_WORLD_DIR_MAKE,    /**< A directory made. */
    VELO_WORLD_DIR_REMOVE,  /**< A directory removed. */
    VELO_WORLD_RENAME       /**< @c path renamed to @c to. */
} velo_world_kind_t;

/** One journal entry, copied out by @ref velo_world_effect_at; the texts are
 *  malloc'd ("" for none), released by @ref velo_world_effect_fini. */
typedef struct velo_world_effect {
    velo_world_kind_t kind;
    char *what;   /**< REFUSED: the capability's name */
    char *path;   /**< as the program first named it */
    char *to;     /**< RENAME: the destination as named */
    int64_t size; /**< FILE_WRITE: the file's size in the World now */
} velo_world_effect_t;

/** The capability a refused effect needed. */
typedef enum velo_world_cap {
    VELO_WORLD_CAP_FS,    /**< a file or directory write */
    VELO_WORLD_CAP_PROC,  /**< a child process */
    VELO_WORLD_CAP_NET,   /**< a socket: connect or listen */
    VELO_WORLD_CAP_EXTERN /**< an `@extern` C call not declared contained */
} velo_world_cap_t;

/** A new, empty World. One reference for the caller; NULL on OOM. */
velo_world_t *velo_world_create(void);

/** Takes one more reference; answers @p world. NULL-safe. */
velo_world_t *velo_world_retain(velo_world_t *world);

/** Drops one reference; the last frees the World. NULL-safe. */
void velo_world_release(velo_world_t *world);

/** The World the running task (or this offload helper's job) is in,
 *  borrowed; NULL outside one. */
velo_world_t *velo_world_current(void);

/** What @ref velo_world_install replaced, for @ref velo_world_uninstall. */
typedef struct velo_world_slot {
    bool on;
    velo_world_t *world;
} velo_world_slot_t;

/** Makes @p world (borrowed; NULL for none) what this thread's effects run
 *  in, ahead of any session, until @ref velo_world_uninstall. For a thread
 *  working on another task's behalf (an offload helper), beside
 *  velo_session_cwd_install. */
velo_world_slot_t velo_world_install(velo_world_t *world);

/** Puts back what @ref velo_world_install answered. */
void velo_world_uninstall(velo_world_slot_t prev);

/**
 * @brief Refuses an effect in @p world: journals REFUSED (@p cap, the text
 *        @p verb, a space, @p object) and answers VELO_ERROR_FILE_SIMULATED.
 *
 * A NULL @p object journals @p verb alone. Out of memory, the entry is lost
 * and the effect is refused all the same.
 */
velo_error_code_t velo_world_refuse(velo_world_t *world, velo_world_cap_t cap,
                                    const char *verb, const char *object);

/** Journals that @p world's session moved its cwd to @p cwd (one CHDIR
 *  entry, the latest cwd). */
void velo_world_note_chdir(velo_world_t *world, const char *cwd);

/** Forgets @p world's journal and removes its overlay; every later write in
 *  it is refused. */
void velo_world_discard(velo_world_t *world);

/** True once @ref velo_world_discard ran. */
bool velo_world_discarded(velo_world_t *world);

/** The journal's length. */
size_t velo_world_effect_count(velo_world_t *world);

/**
 * @brief Entry @p i of @p world's journal into @p out (zeroed when there is
 *        none); release it with @ref velo_world_effect_fini.
 * @return false when @p i is past the end (a discard meanwhile) or on OOM.
 */
bool velo_world_effect_at(velo_world_t *world, size_t i,
                          velo_world_effect_t *out);

/** Frees @p effect's texts. */
void velo_world_effect_fini(velo_world_effect_t *effect);

/** How many Worlds are alive in the process (made and not yet freed). */
size_t velo_world_live(void);

#endif /* VELO_WORLD_H */
