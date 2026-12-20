/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file chan_bind_plan.h
 * @brief Which names hold their channel alone (docs/channel-lifetime.md
 *        "Per-binding release"): the shared rule both backends read before
 *        a binding to a received or a freshly minted channel releases the
 *        channel the name held before.
 *
 * A received channel element (Chan[Chan[T]]) is a counted reference, adopted
 * into the receiving task's channel pool; a `Chan()` mint is the minting
 * task's pool's reference. Without this plan the pool holds every channel
 * the task was sent or minted until the task ends (a sent channel is never
 * recycled at its close). For a name this plan admits, each receive or mint
 * bound to the name replaces its previous one: the channel the name held
 * before is released (this pool's reference only; a channel another holder
 * keeps, such as the task it was sent to, lives on).
 *
 * That is sound when no copy of the name's value can outlive the next
 * binding of the name, so the plan admits a name only when every READ of it
 * is one of the positions that keep no pointer: the channel operand of
 * `send` / `recv` / `close`, the value of a `send` (the slot takes a counted
 * reference of its own) and the iterable of a `for x in nm` whose body
 * never rebinds nm (the loop holds the channel it started on). A write (an
 * assignment, a `let`, a loop variable, a capture) never copies the old
 * value out. Anything else (an alias, a field or container store, a call or
 * spawn argument, a return, a lambda) keeps the pool hold. A generator task
 * is never admitted: its frame runs on whichever task pulls it.
 */
#ifndef VELO_LANG_CHAN_BIND_PLAN_H
#define VELO_LANG_CHAN_BIND_PLAN_H

#include <stdbool.h>
#include <stdint.h>

#include "velo/lang/ast.h" /* velo_ast_node_t */

/**
 * @brief May a received or minted channel bound to the name (@p nm, @p nl)
 *        of the task or function @p decl release the channel the name held
 *        before?
 *
 * Reads the checked tree only, so both backends answer it alike over the
 * same tree. False for a NULL @p decl, a body-less one and a generator.
 */
bool velo_lang_chan_binding_releases(const velo_ast_node_t *decl,
                                     const char *nm, uint32_t nl);

#endif /* VELO_LANG_CHAN_BIND_PLAN_H */
