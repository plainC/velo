/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_flow.h
 * @brief The checker's per-symbol FLOW FACTS, listed ONCE.
 *
 * Every fact the checker tracks per local binding along a control-flow path
 * is one row of TC_FLOW_FACTS below. The row names the fact's C type and its
 * rule for every edge kind; `sym_flow_t` (typecheck_internal.h) is GENERATED
 * from the same table, and every edge operation in typecheck_flow.c expands
 * the table, so a fact cannot exist without a rule for every edge (a row with
 * a missing column does not compile, an unknown rule token does not either).
 * That closes the "a new fact is threaded by hand through every join" defect
 * class (docs/checker-flow-design.md section 2.2).
 *
 * Pure preprocessor: the table expands to the C types it names (`type_t`,
 * `bool`, `uint32_t`, `int`, `const velo_ast_node_t *`, `tc_reach_t`), so
 * only a file that has them in scope (typecheck_internal.h) expands it.
 *
 * THE FACTS (what each one means; the rules are the columns):
 * - `poisoned`: mutually-exclusive paths left this name at DIFFERENT types;
 *   a USE errors until a fresh unannotated binding un-poisons it. Without it
 *   the last-checked arm's type silently wins and the VM dereferences the
 *   other arm's value through it.
 * - `ty`: the binding's type, with its top-level refinement and
 *   its nested refinements in the one `type_t`. Its join POISONS on a
 *   disagreement (so it is ordered after `poisoned`).
 * - `moved` (+ `moved_line`, the spawn's line the error names): a Socket/
 *   File value passed as a spawn argument; ownership went to the
 *   child, so a USE errors until a rebinding revives the name. Set by
 *   mark_moved_spawn_args; read by sym_read_blocked and the defer re-check.
 * - `owns_handle`: a Socket/File binding that provably OWNS its
 *   handle (a task/method parameter, bound straight from a builtin that
 *   mints one: `accept(s) !`, `connect(...) !`, a `case c:` capture of one, or
 *   from a velo task whose parameters are all int/float/bool/str/char/enum
 *   or a List/Set/Dict of those, sig_handle_free). Anything else (another velo
 * call's result, a field, an element, another local) may ALIAS a handle that
 * stays reachable, so a spawn may not MOVE it (read by mark_moved_spawn_args).
 * Set by the binding sites that prove it (sym_set_owns_handle,
 * handle_expr_owns).
 * - `has_conc` (+ `conc`, valid iff has_conc): the CONCRETE
 *   static type a protocol/sum-typed local's declaration bound it to (`s:
 *   Sized = Box(1, 2)` records `Box[int]`), so a capture walk may walk what
 *   the name holds. Set only by sym_set_concrete; the `conc_dead` write-set
 *   (tc_t) is its belt. The belt is also why this row has no `weakens` and no
 *   `rebind` rule: every write (sym_define on an existing name,
 *   check_assign_target) adds the name to `conc_dead`, which makes the
 *   holding unusable for good, so a wiped flag could never be read; and the
 *   holding is unusable inside any loop (tc_conc_usable's n_loops), so a
 *   re-check of a loop body could never see it drop. Only the JOIN is live,
 *   for a name declared fresh in two sibling arms (no write to see): pinned
 *   by flow_cell_has_conc_join_chan_then / _else.
 * - `defer_line` (+ `defer_depth`, the block_depth it was declared at):
 *   the line of a declared, still-armed `defer`/`errdefer` whose
 *   body reads this name (0 = none). That body was checked at the name's
 *   type AT THE DECLARATION, so retyping the name afterwards is refused
 *   (fail_defer_retype). Armed by the DEFER arm. Its join is `current`:
 * a pin armed in an arm or a loop body is cleared at that
 *   block's end (scope_exit), so an ordinary join sees the same pin on both
 *   sides (armed in an enclosing block). The only joins that see two
 *   different pins are the loop-jump edge folds (flow_acc_fold clears the
 *   pins armed inside the loop right after joining) and the defer-exit
 *   accumulators (their state is read only by the defer body's re-check,
 *   where fail_defer_retype refuses every outer retype before it looks at a
 *   pin), so the merged value is never read: nothing to merge.
 * - `maybe_unassigned`: DEFINITE ASSIGNMENT, the name was bound
 *   on only SOME of the paths that reach this point (an arm, a loop body that
 *   may run zero times), so a USE errors. A path that DIVERTS contributes no
 *   exit state to a branch join (stmt_diverts); a break/continue reaches its
 *   LOOP's join instead.
 * - `declared_unset`: bound by a declaration WITHOUT an
 *   initializer (`mut f: (int) -> int`). Only the WORDING of
 *   maybe_unassigned's error reads it.
 * - `annotated`: declared with a type (fixed) vs inferred (re-typable). STICKY:
 *   a name declared with a type on ANY path stays fixed past the join (OR), so
 *   the verdict does not depend on which arm is written second.
 *   It WEAKENS at a loop head: a back edge that declares a type
 *   after the body retyped the name makes iteration 2 begin with a fixed name,
 *   so the body is re-checked (straight-line unrolling refuses the retype).
 * - `mutable`: a `mut` binding/param (or `self`); set once, at birth. AND at a
 *   join: a name that is immutable on ANY path is immutable past it, so the
 *   verdict does not depend on which arm is written second.
 * - `frozen` (+ `frozen_origin`, the binding node the diagnostic names):
 *   docs/mutability-design.md 1.3. The value the name holds
 *   is OWNED by an immutable binding (owner-rooted): an immutable
 *   parameter, a non-`mut self`, an immutable local bound to a fresh value
 *   (it owns it), or any binding bound from a chain into one of those
 *   (tc_expr_frozen, the one predicate). A `mut` binding may hold a frozen
 *   value (lazy); check_mutation_root refuses mutating it, and a
 *   frozen argument to a `mut` parameter (D3/D3f) or a frozen value stored
 *   into a borrowed object (D7) is refused. Only a freezable value is ever
 *   frozen (tc_type_freezable). JOIN `frozen`: OR, the origin moving with
 *   it (an immutability fact joins toward the more restricted side, the S5
 *   lesson); it WEAKENS (a loop body that rebinds a `mut` name to a frozen
 *   value re-checks from the head, so a mutation earlier in the body is
 *   refused on the next iteration). ONE_SIDED `keep`: a carried name keeps
 *   the other path's answer (it is maybe-unassigned there anyway, and a
 *   rebind recomputes it). REBIND `site`: every binding (define / fixed /
 *   inferred) takes the site's answer (tc_rebind_t.frozen, computed with
 *   tc_expr_frozen BEFORE flow_rebind; a `define` leaves it false and the
 *   site sets it after, sym_set_frozen); a bare `write` (`+=` included)
 *   leaves it. DEFER_EXIT `frozen`: OR (a defer body runs after the code
 *   that follows it, so a body that rebinds the name to a fresh value must
 *   not unfreeze that code).
 * - `borrowed`: door D7. The binding is a `mut` parameter or
 *   a `mut self` (a `mut` lambda parameter too): its object is the CALLER's,
 *   so storing a frozen value into it would hand the caller a mutable alias
 *   of an immutable binding. Set by the parameter binders, and REBIND
 *   `site` like `frozen`: a binding from a chain into a borrowed root is
 *   borrowed too (tc_expr_frozen's root walk answers both), any other
 *   rebinding clears it (the name then holds a value of this task's). OR
 *   at a join and at a defer exit (conservative: borrowed on any path); it
 *   WEAKENS like `frozen` (a loop body that binds a `mut` local to a chain
 *   into a `mut` parameter re-checks a store earlier in the body).
 * - `owned_below`: a binding frozen through a parameter's object that may
 *   instead HOLD what an immutable local owns (`xs if c else [p]`): that
 *   local's origin, read only by D10's yield summary (the message keeps
 *   `frozen_origin`). Joined toward the non-NULL side.
 * - `interior_frozen` (+ `interior_origin`): docs/mutability-design.md 1.3,
 *   the value's own object is free but a member at depth >= 1 is frozen (a
 *   fresh spine holding one: `[ys]`, `Box(ys)`, a `.copy()` of a nested
 *   frozen value; or a `mut` local a frozen value was STORED into, door D6,
 *   which ORs it in through sym_set_interior_frozen on the store's root).
 *   Read by tc_expr_frozen (a member of such a name is frozen) and door D5
 *   (a mutation at depth >= 1 is refused). JOIN `interior`: OR with the
 *   origin, like `frozen`; it WEAKENS (a store late in a loop body refuses a
 *   member mutation earlier in it on the next iteration); REBIND `site`;
 *   DEFER_EXIT `interior`: OR.
 * - `shared` / `members_shared`: DEC-802-9 (b). Another binding (or a
 *   lambda's capture) may reach this name's own object (`shared`: `mut ws =
 *   zs` marks both), or an object below it (`members_shared`: `for row in
 *   grid`, `mut l = b.xs`, `[zs]`, `zs.copy()` mark the root). The D6
 *   setter marks ONE root, so a store of a frozen value into an object
 *   another binding may reach is refused instead (tc_check_store_frozen).
 *   Set on the new binding by the site, on the roots it reaches by
 *   tc_note_shares; OR at a join and a defer exit; they WEAKEN.
 * - `key_changeable`: D11 (DEC-1405 b). The value bound may share an object
 *   a binding not frozen by this task can change (`b = Box(k)` of a `mut`
 *   k), so the name is no frozen owner a Dict key or Set element may come
 *   from (tc_check_key_insert). Set by the site; OR, WEAKENS, as `shared`.
 * - `reach`: docs/mutability-design.md DEC-802-4 (b), the roots of the
 *   callable being checked (its parameters, `self`, or a value from outside
 *   it) the binding's value may reach, and how (tc_reach_t). A parameter
 *   reaches its own slot; a binding takes its value's reach (the `site`
 *   rule) and a store ORs the stored value's reach into the store's roots
 *   one level down. A `return` / `yield` / `fail` folds its value's reach
 *   into the callable's return reach, which a CALL of it reads. JOIN
 *   `reach`: bitwise OR (a root reached on any path); it WEAKENS (a store
 *   late in a loop body reaches the head's state on the next iteration);
 *   DEFER_EXIT `reach`: OR; WIDEN: every bit (a finite lattice that never
 *   needs it in practice).
 * - `fn_src`: DEC-802-4 (b), the lambda or task a function-typed binding
 *   is known to hold (NULL: unknown), so a call through it reads that
 *   callable's return reach. JOIN `fn_src`: kept when both paths agree,
 *   NULL otherwise; it WEAKENS; DEFER_EXIT `fn_src`: the same meet.
 * - present: a `T | None` local is proved non-None on this path
 *   (docs/optional-design.md DEC-OPT-7): set by a None test's edge
 *   (tc_narrow_cond) and by a write of a value that is not optional; a read
 *   then types T (velo_ast_read_unwraps). JOIN `both`; it WEAKENS (a loop
 *   body that writes an optional re-checks); a name one path bound starts
 *   unproved; a defer body's exit keeps it only when both sides prove it.
 * - present_fields: bit i proves field i of this binding's struct present
 *   (a `p.x is not None` edge), so a `p.x` read types the payload. Set only
 *   on a binding tc_field_root_narrows admits (frozen, unshared, not a
 *   parameter's) and only for a field index below 64; any rebinding of the
 *   name clears it, and a `yield` clears every name's
 *   (tc_unprove_fields). JOIN `fields`: bitwise AND; it WEAKENS;
 *   DEFER_EXIT `fields`: AND.
 * - `lent` (+ `lent_depth`, the block_depth of the `with Domain()` body the
 *   lend belongs to, and `lent_line`, the spawn's line): DEC-1573-1 (b),
 *   bit i = this struct binding's field i is LENT to a task spawned inside
 *   that Domain (`spawn f(p.stdout) inside d`), which shares the Socket
 *   until the block's join. A use of the name, other than a read of a field
 *   that is not lent, errors (tc_lend_use_blocked). Set by
 *   mark_moved_spawn_args; JOIN `lent`: OR (both sides' lends belong to one
 *   open block, the only depth a lend may have); DEFER_EXIT `lent`: OR;
 *   SCOPE_EXIT `lent`: cleared when the Domain's body block is left, on its
 *   end or on a jump out of it (the join has run by then).
 *   The two companions sit where sym_flow_t packs them; the `lent` row's
 *   join and defer rule carry them, wherever they are.
 *
 * THE COLUMNS. X(c_type, field, join, weakens, one_sided, rebind,
 * defer_exit, scope_exit):
 * - join: the CURRENT path's record met with ANOTHER live path's (sym_merge).
 *   `either` OR (true is the bottom); `both` AND (false is the bottom);
 *   `fields` bitwise AND (0 is the bottom);
 *   `reach` bitwise OR; `fn_src` equal or NULL; `lent` bitwise OR;
 *   `current` the current side wins (not merged: `defer_line`, whose
 *   two-pin joins are never read); `with` a companion joined by the row it
 *   follows; `ty`, `moved`, `conc`, `frozen`, `interior` a fact-specific
 *   join in typecheck_flow.c.
 * - weakens: does a drop at a loop head ask for a re-check? `yes`, `no`, or
 *   `handle` (only when the name is a Socket/File: every parameter owns its
 *   value, and an ordinary one re-assigned in a loop must not force one).
 * - one_sided: a name only ONE path bound. `keep`: the current path's own
 *   stays, and a name carried over from the other path copies its value;
 *   `define`: the carried name gets what sym_define gives a fresh binding;
 *   `unassigned`: true on both (not DEFINITE past the join).
 * - rebind: a write to an existing name (flow_rebind, tc_rebind_t):
 *   `keep`; `clear` false on every binding (`define` / `fixed` / `inferred`),
 *   untouched by a bare `write`; `wipe` false on every write, `write`
 *   included; `define_clears` false only on a fresh unannotated binding
 *   (`define` or an inferred local's plain `inferred` rebind;
 *   a fixed-type assignment does not un-poison);
 *   `retype` the new type on `define` / `inferred`; `owns` false on `define`,
 *   the site's proof on `fixed` / `inferred`; `define_sets` the new value on
 *   `define`; `site` the site's tc_rebind_t field of the same name on
 *   `define` / `fixed` / `inferred` (zero on a plain define), untouched by a
 *   bare `write`. (`wipe` is no row's now: has_conc's old rule, see its fact.)
 * - defer_exit: an OUTER name after a defer body (which runs at scope exit,
 *   after the code that follows): `keep` the body's effect stands; `restore`
 *   the entry's; `sticky` moved if either side moved, the entry's line;
 * `both` AND; `either` OR; `frozen` / `interior` OR with
 *   the entry's origin (docs/mutability-design.md 1.7); `lent` OR; `with` a
 *   companion.
 * - scope_exit: leaving a block (its end, or a jump out of it): `keep`;
 *   `pin` clears a defer pin armed at or below the block; `lent` clears a
 *   lend made at or below it; `with`.
 */

#ifndef VELO_LANG_TYPECHECK_FLOW_H
#define VELO_LANG_TYPECHECK_FLOW_H

/* clang-format off */
#define TC_FLOW_FACTS(X)                                                       \
    /* c_type    field             join     weakens one_sided   rebind         defer_exit scope_exit */ \
    X(bool,     poisoned,         either,  yes,    keep,       define_clears, keep,      keep)       \
    X(uint32_t, lent_line,        with,    no,     keep,       keep,          with,      with)       \
    X(type_t,   ty,               ty,      yes,    define,     retype,        keep,      keep)       \
    X(bool,     moved,            moved,   yes,    keep,       clear,         sticky,    keep)       \
    X(uint32_t, moved_line,       with,    no,     keep,       keep,          with,      keep)       \
    X(bool,     owns_handle,      both,    handle, define,     owns,          both,      keep)       \
    X(bool,     has_conc,         conc,    no,     define,     keep,          keep,      keep)       \
    X(int,      lent_depth,       with,    no,     keep,       keep,          with,      with)       \
    X(type_t,   conc,             with,    no,     define,     keep,          keep,      keep)       \
    X(uint32_t, defer_line,       current, no,     keep,       keep,          keep,      pin)        \
    X(int,      defer_depth,      with,    no,     keep,       keep,          keep,      with)       \
    X(bool,     maybe_unassigned, either,  no,     unassigned, clear,         restore,   keep)       \
    X(bool,     declared_unset,   either,  no,     keep,       keep,          restore,   keep)       \
    X(bool,     annotated,        either,  yes,    define,     define_sets,   keep,      keep)       \
    X(bool,     mutable,          both,    no,     define,     keep,          keep,      keep)       \
    X(bool,     frozen,           frozen,  yes,    keep,       site,          frozen,    keep)       \
    X(const velo_ast_node_t *, frozen_origin, with, no, keep,  site,          with,      keep)       \
    X(bool,     borrowed,         either,  yes,    keep,       site,          either,    keep)       \
    X(bool,     interior_frozen,  interior, yes,   keep,       site,          interior,  keep)       \
    X(const velo_ast_node_t *, interior_origin, with, no, keep, site,         with,      keep)       \
    X(const velo_ast_node_t *, owned_below, owned, no, keep,    site,          owned,     keep)       \
    X(bool,     shared,           either,  yes,    keep,       site,          either,    keep)       \
    X(bool,     members_shared,   either,  yes,    keep,       site,          either,    keep)       \
    X(bool,     key_changeable,   either,  yes,    keep,       site,          either,    keep)       \
    X(bool,     present,          both,    yes,    define,     site,          both,      keep)       \
    X(uint32_t, lent,             lent,    no,     keep,       keep,          lent,      lent)       \
    X(uint64_t, present_fields,   fields,  yes,    define,     clear,         fields,    keep)       \
    X(tc_reach_t, reach,          reach,   yes,    keep,       site,          reach,     keep)       \
    X(const velo_ast_node_t *, fn_src, fn_src, yes, keep,      site,          fn_src,    keep)
/* clang-format on */

#endif /* VELO_LANG_TYPECHECK_FLOW_H */
