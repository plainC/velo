/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file task_list.h
 * @brief Task-specific circular intrusive doubly-linked list.
 *
 * Uses the existing next/prev fields in velo_task_header_t directly.
 * The sentinel node must be a velo_task_header_t — typically the
 * scheduler's own header, consistent with the "everything is a
 * task" policy.
 *
 * Empty list invariant:  head->next == head && head->prev == head
 * Out-of-list invariant: task->next == NULL && task->prev == NULL
 */
#ifndef VELO_TASK_LIST_H
#define VELO_TASK_LIST_H

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>

#include "velo/types.h"

/**
 * @brief Initialises a sentinel node as an empty circular list.
 */
static inline void
velo_task_list_init(velo_task_header_t *head)
{
    head->next = head;
    head->prev = head;
}

/**
 * @brief Returns true when the list contains no tasks.
 */
static inline bool
velo_task_list_empty(const velo_task_header_t *head)
{
    return head->next == (velo_task_header_t *)head;
}

/**
 * @brief Returns true when the list contains two or more tasks.
 *
 * Used by work-stealing to ensure at least one task remains with the victim
 * after the steal.
 */
static inline bool
velo_task_list_has_multiple(const velo_task_header_t *head)
{
    return head->next != (velo_task_header_t *)head && head->next != head->prev;
}

/**
 * @brief Appends a task to the back of the list (FIFO enqueue).
 */
static inline void
velo_task_list_add_tail(velo_task_header_t *head, velo_task_header_t *task)
{
    task->next = head;
    task->prev = head->prev;
    head->prev->next = task;
    head->prev = task;
}

/**
 * @brief Prepends a task to the front of the list (the next pop_front).
 *
 * The mirror of velo_task_list_add_tail; velo_scheduler_queue_task_front's
 * link (a sync-called callee's hand-off).
 */
static inline void
velo_task_list_add_head(velo_task_header_t *head, velo_task_header_t *task)
{
    task->prev = head;
    task->next = head->next;
    head->next->prev = task;
    head->next = task;
}

/**
 * @brief Removes and returns the front task (FIFO dequeue), or NULL if empty.
 *
 * The returned task has next and prev set to NULL.
 */
static inline velo_task_header_t *
velo_task_list_pop_front(velo_task_header_t *head)
{
    if (velo_task_list_empty(head)) {
        return NULL;
    }
    velo_task_header_t *task = head->next;
    head->next = task->next;
    task->next->prev = head;
    task->next = NULL;
    task->prev = NULL;
    return task;
}

/**
 * @brief Removes and returns the back task (work-steal), or NULL if empty.
 *
 * The returned task has next and prev set to NULL.
 */
static inline velo_task_header_t *
velo_task_list_pop_back(velo_task_header_t *head)
{
    if (velo_task_list_empty(head)) {
        return NULL;
    }
    velo_task_header_t *task = head->prev;
    head->prev = task->prev;
    task->prev->next = head;
    task->next = NULL;
    task->prev = NULL;
    return task;
}

/**
 * @brief Removes a task from whatever list it is currently in.
 *
 * Splices the task's neighbours together and sets its own next and prev to
 * NULL. The task must be in a list; calling this on an already-isolated task
 * (next == NULL) is undefined behaviour.
 *
 * @param task Task to remove.
 */
static inline void
velo_task_list_del(velo_task_header_t *task)
{
    /* The precondition, ASSERTED rather than only documented: it is what the
     * two dereferences below already require, and stating it here is also the
     * only way the static analyser can know it (it proves a possibly-NULL
     * `prev` from any caller that guards on `next` alone). */
    assert(task->next != NULL && task->prev != NULL &&
           "velo_task_list_del: task must be in a list (both links set)");
    task->prev->next = task->next;
    task->next->prev = task->prev;
    task->next = NULL;
    task->prev = NULL;
}

/**
 * @brief True if @p task is reachable from @p head. O(n); DEBUG ASSERTS ONLY.
 *
 * Exists so a caller that unlinks on `task->next != NULL` can assert WHICH
 * list it is unlinking from — "on some list" and "on the list I mean" are
 * different claims, and only the second is safe when other lists carry
 * accounting (the ready bands' per-band counts).
 *
 * DELIBERATELY a header static inline despite meeting none of the review
 * checklist's performance criteria for one (it is O(n) and debug-only, and its
 * sole caller today is scheduler.c, where `static bool` would do). It sits here
 * to match velo_task_list_count directly below — identical "tests and
 * diagnostics only" shape — and because the coming ps/proc snapshot consumer
 * wants it too. Revisit if it still has one caller when that lands.
 */
static inline bool
velo_task_list_contains(const velo_task_header_t *head,
                        const velo_task_header_t *task)
{
    for (const velo_task_header_t *c = head->next; c != head; c = c->next) {
        if (c == task) {
            return true;
        }
    }
    return false;
}

/**
 * @brief O(n) count of entries. Intended for tests and diagnostics only.
 */
static inline size_t
velo_task_list_count(const velo_task_header_t *head)
{
    size_t count = 0;
    const velo_task_header_t *curr = head->next;
    while (curr != head) {
        count++;
        curr = curr->next;
    }
    return count;
}

/**
 * @brief Deletion-safe iteration over all tasks in the list.
 *
 * @param pos  Loop variable (velo_task_header_t *)
 * @param n    Saved-next variable (velo_task_header_t *)
 * @param head Sentinel node
 */
#define velo_task_list_for_each_safe(pos, n, head)                             \
    for ((pos) = (head)->next; (pos) != (head) && ((n) = (pos)->next, 1);      \
         (pos) = (n))

#endif /* VELO_TASK_LIST_H */
