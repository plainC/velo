/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file mangle.h
 * @brief The ONE spelling of the compiler's minting joint, and its families.
 *
 * The compiler mints C names out of the programmer's: a monomorphized generic
 * (`max___G___int`), a `for` loop's bound temps (`x___I___stop`),
 * a module's namespace (`math___M___floor`). Every one joins two halves
 * with a joint BUILT FROM `___`, and the LEXER reserves that run so no source
 * identifier can forge any of them.
 *
 * That is a rule held in two hands — the lexer RESERVES the joint, the checker
 * and the C backend MINT with it — so it must be spelled identically in
 * every hand. Reserving `___` once took four review rounds and produced
 * three real defects, each the same shape: two places that must agree, and only
 * one moved. It could not have gone otherwise. The joint lived at ~40 sites in
 * five mechanisms — `fputs("___")`, `snprintf("___%s")`, `"%s___k"` inline in a
 * format string, `mangled[mlen++] = '_'` three times over, and the lexer's own
 * character walk — so no single grep could find them all, and a sweep is one
 * pattern away from a miss. The fix is not more care. It is this header: the
 * joint is spelled ONCE, here, and every hand reads it.
 *
 * THREE underscores, and the third is doing real work. `__` cannot be reserved:
 * a dunder is `__str__`, so the rule would have to allow `__` at a name's ends
 * and ban it between — and then a minted `A__B` is unforgeable only when BOTH
 * halves hold a non-underscore. They do not: `for _ in …` mints `_` + `__` +
 * `stop`, and `___stop` is writable, because that `__` falls inside the leading
 * run. `___` has no such hole, and is LOOSER besides — `a__b` and `k__stop` are
 * names again, and dunders need no exception.
 *
 * WHAT THIS IS NOT. It owns the joint, not the emitted C namespace. Codegen
 * joins a struct and its method with a SINGLE `_` (`velo_user_Point_run`), so
 * `velo_user_Point___str__` holds `___` that never came from here — it is the
 * method joiner meeting a dunder. Do not "unify" the two: they are different
 * families that happen to collide in the output, and the single-`_` one is why
 * struct `A` + method `b` still clashes with `task A_b`. That, `velo_cgstr`,
 * and `switch_` are in docs/lang/README.md's leak list, and closing them means
 * codegen owning user names rather than emitting them verbatim.
 */
#ifndef VELO_LANG_MANGLE_H
#define VELO_LANG_MANGLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/mangle_reserved.h" /* VELO_MANGLE_SEP */

/* THE FAMILIES. One joint per kind of thing the compiler joins, so that two
 * different families can never mint the same name.
 *
 * Sharing one joint gives `velo_user_shapes___first___int`, which is what
 * that looks like: module`___`name meeting generic`___`typearg, told apart
 * only by position. Nothing was forgeable — the lexer refuses `___` in an
 * identifier — but two families could still AGREE: module `foo` + task `bar`
 * and generic `foo` at type `bar` both wanted `velo_user_foo___bar`.
 *
 * That was not a latent risk waiting on some future slice, and the first
 * version of this comment said it was ("held off by the global checks that
 * per-module namespacing wants to scope"). It was wrong twice over: those
 * checks run in the CHECKER, before codegen applies a module prefix, so they
 * never see the collision at all — and a two-module program that reaches it
 * emitted C that would not compile, from an `--emit-c` that exited 0. It was
 * reachable the day the module prefix landed.
 *
 * TWO PROPERTIES, and they are not the same property. Both are asserted
 * (test_lang_lexer's test_every_family_joint_holds_the_reserved_run), because
 * each was got wrong once and each shipped a collision that `--emit-c` reported
 * as success:
 *
 * 1. EVERY JOINT IS DELIMITED BY THE RUN ON *BOTH* SIDES — `SEP marker SEP`.
 *    Not "holds the run somewhere": an OPERAND is a source identifier, and may
 *    contain anything except the run, so it will absorb any part of a joint the
 *    run does not fence off. Both near-misses were built, and both emitted C
 *    that would not compile:
 *
 *      `___GENERIC_`  absorbed on the RIGHT — `GENERIC_bar` is a legal name, so
 *                     module `foo` + task `GENERIC_bar` mints what generic
 *                     `foo` at `bar` mints.
 *      `_GENERIC___`  absorbed on the LEFT — `max_GENERIC` is a legal module,
 *                     so that module + the MODULE joint mints what generic
 *                     `max` at `foo` mints.
 *
 *    A run on each side is the only thing out of an operand's reach, and it
 *    needs no second reserved word: the lexer's existing rule does all of it.
 *    Flip SEP to a disjoint `_Q_` and every family moves with it — joints,
 *    reservation, diagnostic.
 *
 * 2. THE JOINT SET IS PREFIX-FREE. Pairwise-distinctness is NOT this, and was
 *    what the first version of the test asserted — the colliding set passed it.
 *    A joint's right operand is not always a source identifier: a MONO CLONE's
 *    decl name is minted and holds a joint of its own by design. So a name is a
 *    SEQUENCE of joints, and if one joint prefixes another the sequence
 *    RE-PARSES. As observed, with MODULE a bare `___` and the generic marker
 *    still spelled `GENERIC`, both of these minted the one symbol
 *    `velo_user_foo___GENERIC___GENERIC___int`:
 *
 *      module `foo`'s generic `GENERIC`, at int   (foo + ___ + a clone)
 *      main's generic `foo`, at `GENERIC__[int]`  (foo + ___GENERIC___ + a arg)
 *
 *    The reservation protects a joint in ISOLATION and says nothing about a
 *    sequence of them. `--emit-c` exited 0, the VM answered 42, the C did not
 *    compile. Shortening the marker does not fix this — it only moves which
 *    names collide; a bare `___` MODULE is what breaks it.
 *
 * SO MODULE IS MARKED TOO. A bare `___` satisfies (1) trivially — it IS the run
 * — and cannot satisfy (2): by (1) every joint STARTS with the run, so a bare
 * one prefixes all of them. That is why `math___floor` is not available however
 * much nicer it reads.
 *
 * THE MARKERS ARE ONE BYTE because the rule constrains the DELIMITERS, not the
 * marker: `___M___` is exactly as unforgeable as `___MODULE___` and five bytes
 * cheaper per operand — ten for a two-parameter generic. That is not cosmetic.
 * A joint's width is paid by every buffer that holds a mangled name, and the
 * families growing from three bytes to thirteen silently truncated three of
 * them (CG_FOR_TEMP_NAME_MAX, cg_slot_cast's callers, and the expression buffer
 * one frame below it) into C that did not compile. Prefix-freeness is what the
 * markers must preserve — with one-byte markers that reduces to "differ in the
 * first byte", but the general rule (and the test) is prefix-freeness itself: a
 * two-byte marker `AB` and a one-byte `A` share a first byte yet stay
 * prefix-free by the fence, so do not read the shortcut as the rule. */
#define VELO_MANGLE_JOINT_MODULE VELO_MANGLE_SEP "M" VELO_MANGLE_SEP
/** Bytes in VELO_MANGLE_JOINT_MODULE. */
#define VELO_MANGLE_JOINT_MODULE_LEN (sizeof(VELO_MANGLE_JOINT_MODULE) - 1)

/** A monomorphized specialization: `max___G___int`, `Box___G___t`.
 */
#define VELO_MANGLE_JOINT_GENERIC VELO_MANGLE_SEP "G" VELO_MANGLE_SEP
/** Bytes in VELO_MANGLE_JOINT_GENERIC. */
#define VELO_MANGLE_JOINT_GENERIC_LEN (sizeof(VELO_MANGLE_JOINT_GENERIC) - 1)

/** A name the compiler invents that is nobody's declaration — a lowered `for`
 * loop's bound temps (`x___I___stop`), a parking task's run function and task
 * type (`velo_user_f___I___run`, `velo_user_f___I___task_t`), a function
 * value's thunk record, a struct's graph-copy worker (`..._P___I___rec`). */
#define VELO_MANGLE_JOINT_INTERNAL VELO_MANGLE_SEP "I" VELO_MANGLE_SEP
/** Bytes in VELO_MANGLE_JOINT_INTERNAL. */
#define VELO_MANGLE_JOINT_INTERNAL_LEN (sizeof(VELO_MANGLE_JOINT_INTERNAL) - 1)

/** The head of the temporary a destructuring or chained store desugars
 * through (`unpack___I___0`, parser_stmt.c); the checker reads it to tell
 * such a store from a written one. */
#define VELO_MANGLE_UNPACK_TEMP "unpack" VELO_MANGLE_JOINT_INTERNAL
/** Bytes in VELO_MANGLE_UNPACK_TEMP. */
#define VELO_MANGLE_UNPACK_TEMP_LEN (sizeof(VELO_MANGLE_UNPACK_TEMP) - 1)

/** The head of the flag a loop's `else:` clause desugars through
 * (`broke___I___0`, parser_stmt.c's wrap_loop_else); the checker reads it to
 * find the clause of a `for` over a never-ending `__next__`. */
#define VELO_MANGLE_LOOP_ELSE_FLAG "broke" VELO_MANGLE_JOINT_INTERNAL

/** The head of the temporary an `assert` comparison's operand is held in, so
 * its fault text can render the value the comparison saw (`assert___I___0`,
 * typecheck_assert.c). */
#define VELO_MANGLE_ASSERT_TEMP "assert" VELO_MANGLE_JOINT_INTERNAL

/** The head of the temporary a store's value is held in so it runs before
 * the target (`order___I___0`, typecheck_stmt_assign.c's
 * tc_order_value_first). */
#define VELO_MANGLE_ORDER_TEMP "order" VELO_MANGLE_JOINT_INTERNAL
/** Bytes in VELO_MANGLE_ORDER_TEMP. */
#define VELO_MANGLE_ORDER_TEMP_LEN (sizeof(VELO_MANGLE_ORDER_TEMP) - 1)

/** The suffix of a self tail loop's local copy of a `str` / `bytes`
 * parameter (`acc___I___cur`, typecheck_tailcall.c): diagnostics and the
 * debugger show it as the parameter itself. */
#define VELO_MANGLE_TAIL_LOCAL_SUFFIX "cur"
/** The whole tail, joint and suffix: `___I___cur`. */
#define VELO_MANGLE_TAIL_LOCAL                                                 \
    VELO_MANGLE_JOINT_INTERNAL VELO_MANGLE_TAIL_LOCAL_SUFFIX
/** Bytes in VELO_MANGLE_TAIL_LOCAL. */
#define VELO_MANGLE_TAIL_LOCAL_LEN (sizeof(VELO_MANGLE_TAIL_LOCAL) - 1)

/** A REBOUND local's later allocation: velo lets one name hold different C
 * types over its lifetime, and the C backend then declares one variable per
 * (name, allocation) — the first keeps the plain name, later ones are
 * `x___R___2`, `x___R___3`, … (name allocation). */
#define VELO_MANGLE_JOINT_REBIND VELO_MANGLE_SEP "R" VELO_MANGLE_SEP
/** Bytes in VELO_MANGLE_JOINT_REBIND. */
#define VELO_MANGLE_JOINT_REBIND_LEN (sizeof(VELO_MANGLE_JOINT_REBIND) - 1)

/** A MEMBER of a user type's scope — a struct's method
 * (`velo_user_Counter___S___bump`), an enum's member
 * (`velo_user_Color___S___RED`), a generator method's step family
 * (`velo_gen_...`), a protocol's dispatch helper (`velo_dispatch_...`).
 * These joined the owner to the member with a SINGLE `_`, which both your
 * operands may contain — so struct `A` with method `b` collided with your
 * `task A_b`, and struct `A` method `B_c` was the same C name as struct
 * `A_B` method `c` (the leak-list divergence: the VM answered, the C did
 * not compile). The reserved joint makes both unconstructible. */
#define VELO_MANGLE_JOINT_MEMBER VELO_MANGLE_SEP "S" VELO_MANGLE_SEP
/** Bytes in VELO_MANGLE_JOINT_MEMBER. */
#define VELO_MANGLE_JOINT_MEMBER_LEN (sizeof(VELO_MANGLE_JOINT_MEMBER) - 1)

/** A macro system TEMPLATE's hygienic rename (docs/macros-design.md
 * DEC-MACRO-5): a binder a `@quote` introduces — `tmp` in a `swap` macro's
 * body — is renamed `tmp___X___<n>` per EXPANSION (`<n>` a monotonic counter,
 * one value per invocation, shared by every binder that invocation renames)
 * before its holes are filled, so it can never collide with a call-site local
 * of the same spelling — the source cannot spell the joint, so the two `tmp`s
 * cannot be confused by `sym_find`/`local_get`/`cg_alloc_bind` any more than a
 * monomorphized clone's `___G___` name can. M/G/I/R/S are taken; `X` (for
 * "eXpansion") is free. */
#define VELO_MANGLE_JOINT_EXPANSION VELO_MANGLE_SEP "X" VELO_MANGLE_SEP
/** Bytes in VELO_MANGLE_JOINT_EXPANSION. */
#define VELO_MANGLE_JOINT_EXPANSION_LEN                                        \
    (sizeof(VELO_MANGLE_JOINT_EXPANSION) - 1)

/** A COMPREHENSION's loop variable: the parser renames the
 * binder of `[e for x in it if c]` -- and every read of it in the element,
 * dict value and filter -- to `x___C___<n>` (`<n>` a per-parse counter), so
 * the binder lives in the comprehension alone on both backends and a task
 * local of the same spelling is neither read nor written by it. Diagnostics
 * scrub the joint and its digits back to `x`, as for EXPANSION. `C` (for
 * "Comprehension") is free. */
#define VELO_MANGLE_JOINT_COMPREHENSION VELO_MANGLE_SEP "C" VELO_MANGLE_SEP
/** Bytes in VELO_MANGLE_JOINT_COMPREHENSION. */
#define VELO_MANGLE_JOINT_COMPREHENSION_LEN                                    \
    (sizeof(VELO_MANGLE_JOINT_COMPREHENSION) - 1)

/** Between the segments of a PACKAGE module path: `gpu.cuda` is spelled
 * `gpu___P___cuda` wherever a C identifier holds the module, so a package
 * module's task is `velo_user_gpu___P___cuda___M___launch`
 * (docs/packages-design.md DEC-PKG-6). Always inside a module qualifier, so a
 * symbol still says where the module path ends. `P` (for "Package") is
 * free. */
#define VELO_MANGLE_JOINT_PACKAGE VELO_MANGLE_SEP "P" VELO_MANGLE_SEP
/** Bytes in VELO_MANGLE_JOINT_PACKAGE. */
#define VELO_MANGLE_JOINT_PACKAGE_LEN (sizeof(VELO_MANGLE_JOINT_PACKAGE) - 1)

/* THE EMITTED-C USER PREFIX. Every name the C backend mints out of a user
 * declaration opens with this — `velo_user_helper`, `struct velo_user_Point`,
 * `velo_user_Counter___S___bump`. It is the ONE family with EXTERNAL linkage in
 * the emitted C: `nm` over every `.velo` example object defines exactly
 * `velo_user_*` plus the linked runtime, and nothing else (the sibling helper
 * families — `velo_new_`, `velo_gen_`, `velo_dispatch_`, `velo_cguser_` —
 * are all `static`, so they cannot meet another unit's).
 *
 * Which is why it is the one that had to become USER-GIVEN. Two emitted units
 * in one binary shared a flat namespace: two modules each with a top-level
 * `task helper` both defined `velo_user_helper`, and the link failed on that
 * symbol alone (measured — it is the only `multiple definition` either
 * `--emit-lib` or `--emit-module` produces for such a pair). `@abi[prefix=…]`
 * on a module replaces this default for the whole unit.
 *
 * DEFAULT-UNCHANGED IS LOAD-BEARING, not politeness: an unattributed program
 * emits byte-identical C to what it emitted before, so no committed `.gen.c`
 * artifact needs regenerating and "nothing moved" is provable rather than
 * likely — the same argument user_name_parts makes for leaving the MAIN module
 * unqualified.
 *
 * WHAT THE PREFIX DOES NOT REACH, and each for its own reason:
 *   - `velo_module_<stem>` / the `<stem>_<task>` @export wrappers — a DIFFERENT
 *     naming axis (the source FILE's stem), already per-unit, and the loader
 *     ABI a host links against by name.
 *   - `velo_cg*` / `velo__*` — the runtime's own namespace, shared by every
 *     unit on purpose. A user prefix that reached it would be the drift nobody
 *     debugs, which is why the validator refuses a `velo`-leading prefix.
 *   - the ENTRY pair `velo_user_main___I___task_t` / `velo_user_main___I___run`
 *     — internal linkage plus a fixed ABI: tests/system/codegen_driver.c
 * constructs them by name, exactly as the VM finds `main` by strcmp. Not
 * linkage surface, so not the prefix's to move. */
#define VELO_MANGLE_USER_PREFIX "velo_user_"

/* The longest `@abi[prefix=…]` VALUE accepted, in bytes — the trailing `_` the
 * backend appends is not counted.
 *
 * A cap rather than no cap because a mangled name is assembled into fixed
 * buffers (user_name_str's callers size `char[128]`), and a prefix eats that
 * budget before the user's own name does. Overrun is REFUSED there rather than
 * truncated, so a long prefix costs a clean decline and never a silent
 * collision; this cap just moves the refusal to the attribute, where it can
 * name the cause. */
#define VELO_MANGLE_USER_PREFIX_MAX 32

/** Why @p s (@p len bytes) may not be a unit's emitted-C symbol prefix — a
 * message fragment completing "the `@abi` prefix …" — or NULL if it may be one.
 *
 * The rule lives HERE, beside the joint it has to avoid, because it is a
 * name-MINTING rule: it is the only reservation a `@abi` value can violate that
 * the lexer's source-level guard never sees. An attribute value is a STRING
 * LITERAL, so `velo_mangle_contains_sep` was never asked about it — a
 * `prefix="a___b"` would have minted names that re-parse as another family's
 * (mangle.h's property 2), from source no identifier rule looks at.
 *
 * Read by the CHECKER (so both backends refuse the same programs, though only
 * the C backend consumes the value) and again by the C backend as a belt. */
const char *velo_mangle_user_prefix_reason(const char *s, uint32_t len);

/**
 * @brief The C spelling of module path @p path (@p len bytes): every '.'
 *        becomes VELO_MANGLE_JOINT_PACKAGE (`gpu.cuda` -> `gpu___P___cuda`).
 *        THE ONE conversion; the loader runs it once per module and every
 *        C-name consumer reads its result.
 * @return The spelling (owned by the caller, NUL-terminated; its length in
 *         @p out_len), or NULL on OOM.
 */
char *velo_mangle_module_path(const char *path, size_t len, size_t *out_len);

/* EVERY suffix a lowered `for` appends to its temp base, as rows.
 *
 * A row, not two lists. The collision check and the loop emitters must agree on
 * this set, and when they were written apart they drifted: the check held
 * {start,stop,step,count,k,seq} while the emitters minted lst/d/s and no `seq`
 * at all — three unchecked and one imaginary. It agreed again only because
 * someone noticed. Generating the enum AND the spelling from one row is what
 * makes the next drift unrepresentable rather than merely absent. */
#define VELO_MANGLE_FOR_TEMP_ROLES(X)                                          \
    X(START, "start")                                                          \
    X(STOP, "stop")                                                            \
    X(STEP, "step")                                                            \
    X(COUNT, "count")                                                          \
    X(K, "k")                                                                  \
    X(LST, "lst")                                                              \
    X(D, "d")                                                                  \
    X(S, "s")                                                                  \
    X(A, "a")                                                                  \
    X(F, "f")                                                                  \
    X(VER, "ver")

/** The longest role spelling a caller must size a temp-name buffer for. */
#define VELO_MANGLE_ROLE_MAX 8

/* A role longer than the cap would silently truncate every temp name in its
 * loop — joint and role both — collapsing start/stop/step/count/k onto one
 * name, with nothing to notice: the emitters ignore the truncation and the
 * collision check truncates identically. So the cap is CHECKED, not documented.
 * Add `X(LONGEST, "a_very_long_role")` and this fails to compile. */
#define VELO_MANGLE_X_ROLE_FITS(name, text)                                    \
    _Static_assert(sizeof(text) - 1 <= VELO_MANGLE_ROLE_MAX,                   \
                   "for-temp role '" text "' exceeds VELO_MANGLE_ROLE_MAX");
VELO_MANGLE_FOR_TEMP_ROLES(VELO_MANGLE_X_ROLE_FITS)
#undef VELO_MANGLE_X_ROLE_FITS

/** The role a `for` temp plays; the loop emitters name one per temp. */
typedef enum {
#define VELO_MANGLE_X_ROLE_ENUM(name, text) VELO_MANGLE_FOR_TEMP_##name,
    VELO_MANGLE_FOR_TEMP_ROLES(VELO_MANGLE_X_ROLE_ENUM)
#undef VELO_MANGLE_X_ROLE_ENUM
        VELO_MANGLE_FOR_TEMP_ROLE_COUNT
} velo_mangle_for_temp_role_t;

/* A role's SPELLING is deliberately not declared here: the enum and the row
 * table are shared (codegen iterates the roles), but only mangle.c turns a role
 * into text, and it is the one place that should. Reaching for the spelling
 * anywhere else is how a second minting site starts. */

/** Write `<base>___I___<role>` — a loop temp's C name — into @p out (@p
 * cap bytes).
 *
 * The name is unforgeable by construction: it holds the joint, and no source
 * identifier may. Returns what `snprintf` would: the length the name WANTED, so
 * `>= cap` means truncated. The collision check needs that distinction (a
 * truncated candidate is not a name it can honestly compare); the loop emitters
 * ignore it, because a base long enough to truncate their buffer cannot reach
 * them. */
int velo_mangle_for_temp(char *out, size_t cap, const char *base,
                         velo_mangle_for_temp_role_t role);

/** Write the name of the derived task playing @p role for declaration @p decl
 * -- `<decl>___I___<role><module id>` -- into @p out (@p cap bytes). THE ONE
 * SPELLING of that name: the checker mints it (derived_task_lex), and the VM
 * and the C backend look the task up by it (an enum's `@derive[name]` task read
 * by a container render). Returns what `snprintf` would, so `>=
 * cap` means truncated. */
int velo_mangle_derived_task(char *out, size_t cap, const char *decl_text,
                             uint32_t decl_len, uint16_t mod_id,
                             const char *role);

#endif /* VELO_LANG_MANGLE_H */
