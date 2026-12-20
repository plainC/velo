/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file vm_kinds.c
 * @brief The bytecode kind walker (see vm_kinds.h, docs/vm-debox-design.md
 *        §R7). The Debug shadow-kind lane is vm_kinds_lane.c.
 *
 * THE WALK. Each reached pc has one abstract state: the operand depth of
 * the frame's span IN SLOTS, the slot kind of every span slot (bottom
 * first) and the kind of every local slot. A CELL-kinded value is TWO
 * slots (DEC-72-R2 (b)): its kind, then VELO_VM_KIND_HI; a
 * bare kind is one. The entry state is an empty span over the rows' kinds
 * (a parameter's from `param_types`, a cell row's HI twin HI). A worklist
 * pops a pc, applies the instruction's TRANSFER (its pops checked, its
 * pushes stamped) and MERGES the result into each successor: the
 * fall-through, a TARGET arg, FOR_ITER's exit edge, GEN_NEXT's three
 * edges, SELECT_*'s two, CHAN_FOR_NEXT's two (through its
 * JUMP_IF_FALSE_BOOL), and the cancel / close LANDINGS, seeded from their
 * park's resume state. A merge at a different depth is a finding (the
 * stack discipline the dispatch loop trusts, vm.c's loop-top comment); a
 * merge of two kinds takes the lattice (kind_join). The walk ends when the
 * worklist is empty.
 *
 * THE WRITTEN SET. Each state also carries one bit per local
 * slot, "STOREd on every path from the entry": the entry sets the leading
 * rows (w_entry_written), a STORE / STORE_W sets its slot(s), a merge takes
 * the INTERSECTION. After the fixpoint every reached local READ (LOAD,
 * LOAD_W, COW_LOCAL) must find its bit set (w_check_reads), else it reads
 * the frame's zeroed slot -- a silent wrong value in Release. TERMINATION:
 * a pc's set only ever loses bits at a merge, and its kinds only climb a
 * finite lattice (kind_join), so each pc is re-enqueued at most nlocals
 * times for the set plus the kinds' height per state slot (the span AND
 * the locals) -- the fixpoint is bounded by n * (nlocals + (maxdepth +
 * nlocals) * lattice height); a landing re-seed is a merge like any other
 * and adds nothing to that bound.
 *
 * THE RULES mirror the arms in src/velo/lang/vm_ops_*.inc row for row;
 * `switch` with no default, so a new opcode row is a compile error here
 * until it has a rule (-Wswitch). Where an arm's pushed kind is not fixed
 * by the opcode or a chunk's tables, the compiler's result-kind row says it
 * (velo_chunk_rkind, S4a); a missing row is a finding (S4d: a value of
 * unknown kind has no width).
 *
 * WIDTH IS CHECKED STRICTLY (S4d): a consumer of a cell kind admits only a
 * cell (a bare value flowing into a sum-typed position is "missing WIDEN",
 * the compiler's emit_widen_to), a bare consumer admits only a bare kind
 * of its class, and ANY is not top but the ANY cell. The width-only
 * pseudo-kinds K_BARE / K_WIDE serve the consumers the lane checks instead
 * (a dynamic call's arguments, a discarded value).
 */

#include "velo/lang/vm_kinds.h"

#include <assert.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/closure.h"    /* a lambda's capture layout (MAKE_CLOSURE) */
#include "velo/lang/extern_ffi.h" /* velo_extern_ctype_t (EXTERN_VIEW) */
#include "velo/lang/fuse.h"       /* velo_fuse_recipe_t (TENSOR_FUSED_BINOP) */
#include "velo/lang/native.h"     /* velo_lang_native_at (CALL_NATIVE) */
#include "velo/lang/served.h"     /* velo_lang_served_operands (SERVED) */
#include "velo/lang/slot.h"       /* the admissibility column */
#include "velo/lang/struct.h"     /* a ctor site's layout kinds (MAKE_STRUCT) */
#include "velo/lang/type.h"
#include "velo/module.h" /* velo_module_arg_kind_t (SPAWN_MODULE) */

/* ------------------------------------------------------------------------ */
/* Kinds                                                                     */
/* ------------------------------------------------------------------------ */

/* The REFERENCE consumer (EQ_REF / NE_REF, a MATCH_TYPE over a bare
 * subject): a struct pointer or NULL -- a struct, or None. A cell operand
 * is NARROWed to its object before it reaches one (compiler.c), so this is
 * one slot. A pseudo-kind of the walker alone, never stored in a state. */
#define K_REF ((velo_vm_kind_t)(VELO_LT_KIND_COUNT + 4))
/* A FILE-or-None consumer (PRINT's target). */
#define K_FILE_OR_NONE ((velo_vm_kind_t)(VELO_LT_KIND_COUNT + 5))
/* An INT-or-BOOL consumer: the arms that normalise a bool operand to its 0/1
 * int (OP_IN's key read: an index, a slice bound, a membership or
 * mapping key) -- Python's bool-is-int. An 8-byte bool slot IS its 0/1
 * int, so S4d needs no conversion there. */
#define K_INTLIKE ((velo_vm_kind_t)(VELO_LT_KIND_COUNT + 6))
/* ANY ONE-SLOT value (width only): a consumer that reads nothing by kind
 * (POP, a discarded result) or whose kinds the lane checks instead (a
 * dynamic call's arguments at the callee's first instruction). */
#define K_BARE ((velo_vm_kind_t)(VELO_LT_KIND_COUNT + 7))
/* ANY TWO-SLOT cell (width only): POP_W's operand, a MATCH_TYPE
 * over a cell subject. */
#define K_WIDE ((velo_vm_kind_t)(VELO_LT_KIND_COUNT + 8))
/* A STR-or-None consumer (PRINT's sep and end). */
#define K_STR_OR_NONE ((velo_vm_kind_t)(VELO_LT_KIND_COUNT + 9))
_Static_assert(VELO_LT_KIND_COUNT + 10 <= 256,
               "the walker's pseudo-kinds no longer fit a velo_vm_kind_t");

static bool
kind_is_cell(velo_vm_kind_t k)
{
    return k < VELO_LT_KIND_COUNT &&
           velo_lang_slot_is_cell((velo_lang_type_kind_t)k);
}

/* The operand slots a value of kind @p k occupies. */
static int32_t
kind_width(velo_vm_kind_t k)
{
    return kind_is_cell(k) || k == K_WIDE ? 2 : 1;
}

const char *
velo_lang_vm_kind_name(velo_vm_kind_t kind)
{
    switch (kind) {
    case VELO_LT_ANY:
        return "any";
    case VELO_LT_INT:
        return "int";
    case VELO_LT_FLOAT:
        return "float";
    case VELO_LT_BOOL:
        return "bool";
    case VELO_LT_NONE:
        return "None";
    case VELO_LT_LIST:
        return "list";
    case VELO_LT_FUTURE:
        return "future";
    case VELO_LT_STRUCT:
        return "struct";
    case VELO_LT_STRING:
        return "str";
    case VELO_LT_PROTOCOL:
        return "protocol";
    case VELO_LT_DICT:
        return "dict";
    case VELO_LT_SET:
        return "set";
    case VELO_LT_ENUM:
        return "enum";
    case VELO_LT_CHAN:
        return "chan";
    case VELO_LT_TUPLE:
        return "tuple";
    case VELO_LT_RANGE:
        return "range";
    case VELO_LT_FILE:
        return "File";
    case VELO_LT_SOCKET:
        return "Socket";
    case VELO_LT_FUNC:
        return "func";
    case VELO_LT_VAR:
        return "var";
    case VELO_LT_SUM:
        return "sum";
    case VELO_LT_CHAR:
        return "char";
    case VELO_LT_ERRUNION:
        return "errunion";
    case VELO_LT_ARRAY:
        return "Array";
    case VELO_LT_BYTES:
        return "bytes";
    case VELO_LT_HANDLE:
        return "handle";
    case VELO_LT_SHARED_DICT:
        return "shared Dict";
    case VELO_LT_SHARED_SET:
        return "shared Set";
    case VELO_LT_SHARED_LIST:
        return "shared List";
    case VELO_LT_SERVED_DICT:
        return "served Dict";
    case VELO_VM_KIND_GEN:
        return "gen";
    case VELO_VM_KIND_MIXED:
        return "mixed";
    case VELO_VM_KIND_HI:
        return "hi";
    case VELO_VM_KIND_CELL:
        return "cell";
    case K_REF:
        return "ref";
    case K_FILE_OR_NONE:
        return "File|None";
    case K_STR_OR_NONE:
        return "str|None";
    case K_INTLIKE:
        return "int|bool";
    case K_BARE:
        return "<one slot>";
    case K_WIDE:
        return "<two slots>";
    default:
        return "?";
    }
}

bool
velo_lang_vm_kind_admits(velo_vm_kind_t expect, velo_vm_kind_t have)
{
    if (expect == have && expect != VELO_VM_KIND_MIXED) {
        return expect != VELO_VM_KIND_HI;
    }
    if (have == VELO_VM_KIND_HI || have == VELO_VM_KIND_MIXED) {
        return false; /* half a cell, or a merge no reader may trust */
    }
    if (expect == K_WIDE) {
        return kind_is_cell(have) || have == VELO_VM_KIND_CELL;
    }
    if (kind_is_cell(expect)) {
        /* A cell consumer takes any cell: the pair carries the tag (the
         * cell kinds are one representation). A BARE value is the S4e
         * finding: it needs its WIDEN first. */
        return kind_is_cell(have) || have == VELO_VM_KIND_CELL;
    }
    if (kind_is_cell(have) || have == VELO_VM_KIND_CELL) {
        return false; /* a bare read of a cell: the S4d mislowering */
    }
    if (expect == K_BARE) {
        return true; /* any one-slot kind, GEN included */
    }
    if (expect == K_REF) {
        /* An `@extern` handle's `== None` is its pointer's. */
        return have == VELO_LT_STRUCT || have == VELO_LT_HANDLE ||
               have == VELO_LT_NONE;
    }
    if (expect == K_FILE_OR_NONE) {
        return have == VELO_LT_FILE || have == VELO_LT_NONE;
    }
    if (expect == K_STR_OR_NONE) {
        return have == VELO_LT_STRING || have == VELO_LT_NONE;
    }
    if (expect == K_INTLIKE) {
        return have == VELO_LT_INT || have == VELO_LT_ENUM ||
               have == VELO_LT_CHAR || have == VELO_LT_BOOL;
    }
    if (expect == VELO_VM_KIND_GEN || have == VELO_VM_KIND_GEN) {
        return expect == have;
    }
    if (expect >= VELO_LT_KIND_COUNT || have >= VELO_LT_KIND_COUNT) {
        return false; /* a pseudo-kind not handled above: never admitted */
    }
    velo_lang_value_kind_t e;
    velo_lang_value_kind_t h;
    if (!velo_lang_slot_bare_tag((velo_lang_type_kind_t)expect, &e) ||
        !velo_lang_slot_bare_tag((velo_lang_type_kind_t)have, &h)) {
        return false;
    }
    /* NONE into a pointer kind: the zero slot (slot.h's one rule). */
    return e == h ||
           (have == VELO_LT_NONE && velo_lang_slot_bare_admits_none(e));
}

/* The lattice join at a merge point. Equal kinds stay; two cell kinds join
 * to the ANY cell (one representation, read by a cell consumer); a nullable
 * struct absorbs None; two different bare classes, or a bare and a cell
 * (the two WIDTHS disagree), join to MIXED, which no reader may trust.
 *
 * DEFENSIVE since a retype is a NEW local ROW, so no program
 * the compiler emits merges two disagreeing kinds at a join and the MIXED
 * arms are unreachable today. They stay as the walker's loud
 * answer to a compiler regression -- a MIXED slot read by any consumer is a
 * finding -- not as a path a program takes. */
static velo_vm_kind_t
kind_join(velo_vm_kind_t a, velo_vm_kind_t b)
{
    if (a == b) {
        return a;
    }
    if (a == VELO_VM_KIND_HI || b == VELO_VM_KIND_HI) {
        return VELO_VM_KIND_MIXED;
    }
    if (kind_is_cell(a) && kind_is_cell(b)) {
        return VELO_LT_ANY;
    }
    velo_lang_value_kind_t ta;
    velo_lang_value_kind_t tb;
    /* None joins a pointer kind as that kind (the zero slot). */
    if (a == VELO_LT_NONE && velo_lang_vm_kind_admits(b, a)) {
        return b;
    }
    if (b == VELO_LT_NONE && velo_lang_vm_kind_admits(a, b)) {
        return a;
    }
    if (a < VELO_LT_KIND_COUNT && b < VELO_LT_KIND_COUNT &&
        velo_lang_slot_bare_tag((velo_lang_type_kind_t)a, &ta) &&
        velo_lang_slot_bare_tag((velo_lang_type_kind_t)b, &tb) && ta == tb) {
        return a; /* the same bare class (int/enum/char, list/tuple, ...) */
    }
    return VELO_VM_KIND_MIXED;
}

/* The slot kind of a borrowed static type (NULL = ANY, a cell). */
static velo_vm_kind_t
kind_of_type(const velo_lang_type_t *t)
{
    return (velo_vm_kind_t)velo_lang_slot_kind_of_type(t);
}

/* ------------------------------------------------------------------------ */
/* The walk state                                                            */
/* ------------------------------------------------------------------------ */

typedef struct {
    int32_t depth;     /* -1: not reached */
    velo_vm_kind_t *k; /* depth span kinds, then nlocals local kinds */
    uint64_t *wr;      /* the DEFINITELY-WRITTEN set, nwords */
} wstate_t;

/* One state per instruction would make this walk the compiler's hottest
 * allocator, so states are bumped from blocks freed with the walk. Private
 * rather than a velo_arena_t: the arena ledger (VELO_MEMSTATS) reports a
 * program's own arena use, and this is compile-time scratch. */
#define WBLOCK_WORDS ((size_t)8192)

typedef struct wblock {
    struct wblock *next;
    size_t cap;  /* words in data */
    size_t used; /* words handed out */
    uint64_t data[];
} wblock_t;

typedef struct {
    const velo_lang_program_t *program; /* may be NULL (a single chunk) */
    const velo_chunk_t *ch;
    const char *name; /* the function's name slice, for the report */
    uint32_t name_len;
    FILE *report;
    size_t findings;
    size_t unchecked; /* instructions the walk could not cover (no map) */
    bool stats;       /* VELO_VM_KINDS=stats: name every unchecked site */
    size_t nlocals;
    wstate_t *st;     /* per pc */
    wblock_t *blocks; /* the per-pc states' storage (w_state_alloc) */
    uint32_t *work;   /* the worklist */
    size_t nwork;
    uint8_t *inwork;
    size_t maxdepth;
    size_t landing_max;   /* the deepest landing span (relative depth) */
    size_t landing_floor; /* the first landing pc (count: none) */
    /* the working copy of the state being transferred */
    size_t pc;
    int32_t depth;
    velo_vm_kind_t *stk; /* cap slots */
    size_t cap;
    velo_vm_kind_t *loc; /* nlocals */
    uint64_t *wr;        /* nwords: the working definitely-written set */
    size_t nwords;       /* ceil(nlocals / 64), at least 1 */
    bool oom;
} walk_t;

static void
w_fail(walk_t *w, const char *fmt, ...)
{
    w->findings++;
    if (w->report == NULL) {
        return;
    }
    const velo_chunk_t *ch = w->ch;
    uint32_t line = 0;
    uint32_t col = 0;
    const char *path = NULL;
    bool has_pos = velo_chunk_position(ch, w->pc, &line, &col, &path);
    const char *op = w->pc < ch->count ? velo_op_name(ch->code[w->pc].op) : "?";
    fprintf(w->report, "velo: vm kinds: ");
    if (has_pos) {
        fprintf(w->report, "%s:%u:%u: ", path != NULL ? path : "<main>", line,
                col);
    }
    fprintf(w->report, "%.*s@%zu %s: ", (int)w->name_len,
            w->name != NULL ? w->name : "", w->pc, op);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(w->report, fmt, ap);
    va_end(ap);
    fputc('\n', w->report);
}

/* @p bytes of state storage, aligned for a word, or NULL. */
static void *
w_state_alloc(walk_t *w, size_t bytes)
{
    size_t words = (bytes + sizeof(uint64_t) - 1) / sizeof(uint64_t);
    wblock_t *b = w->blocks;
    if (b == NULL || b->cap - b->used < words) {
        size_t cap = words > WBLOCK_WORDS ? words : WBLOCK_WORDS;
        b = malloc(sizeof *b + cap * sizeof(uint64_t));
        if (b == NULL) {
            return NULL;
        }
        b->next = w->blocks;
        b->cap = cap;
        b->used = 0;
        w->blocks = b;
    }
    void *p = b->data + b->used;
    b->used += words;
    return p;
}

static bool
w_reserve(walk_t *w, size_t need)
{
    if (need <= w->cap) {
        return true;
    }
    size_t ncap = w->cap == 0 ? 16 : w->cap;
    while (ncap < need) {
        ncap *= 2;
    }
    velo_vm_kind_t *g = realloc(w->stk, ncap);
    if (g == NULL) {
        w->oom = true;
        return false;
    }
    w->stk = g;
    w->cap = ncap;
    return true;
}

/* The working span reaches @p depth slots at w->pc: the frame depth the VM
 * reserves (velo_chunk_t::max_depth, ::landing_depth) is the deepest any
 * reached pc gets, a landing's counted apart (it runs above its park's). */
static void
w_reach(walk_t *w, size_t depth)
{
    if (depth > w->maxdepth) {
        w->maxdepth = depth;
    }
    if (w->pc >= w->landing_floor && depth > w->landing_max) {
        w->landing_max = depth;
    }
}

static void
w_push_slot(walk_t *w, velo_vm_kind_t k)
{
    if (!w_reserve(w, (size_t)w->depth + 1)) {
        return;
    }
    w->stk[w->depth++] = k;
    w_reach(w, (size_t)w->depth);
}

/* Push a VALUE of kind @p k onto the working span: one slot, or a cell's
 * two (its kind, then HI). */
static void
w_push(walk_t *w, velo_vm_kind_t k)
{
    w_push_slot(w, k);
    if (kind_is_cell(k)) {
        w_push_slot(w, VELO_VM_KIND_HI);
    }
}

/* The slot @p from_top below the top (0 = the top slot), or MIXED past the
 * bottom (an underflow, reported as a finding). */
static velo_vm_kind_t
w_peek_slot(walk_t *w, int32_t from_top)
{
    if (from_top < 0 || from_top >= w->depth) {
        w_fail(w, "operand stack underflow (depth %d, slot %d from the top)",
               (int)w->depth, (int)from_top);
        return VELO_VM_KIND_MIXED;
    }
    return w->stk[w->depth - 1 - from_top];
}

/* The kind of the VALUE whose top slot sits @p from_top slots below the top:
 * a slot's own kind, or -- when it is a cell's HI half -- the cell kind just
 * beneath it. */
static velo_vm_kind_t
w_peek(walk_t *w, int32_t from_top)
{
    velo_vm_kind_t k = w_peek_slot(w, from_top);
    if (k == VELO_VM_KIND_HI) {
        return w_peek_slot(w, from_top + 1);
    }
    return k;
}

/* Check the VALUE whose top slot sits @p from_top slots below the top
 * against @p expect's reader, naming the operand @p what in a finding. A
 * cell consumer requires the HI half on top and its kind beneath; a bare
 * one requires a one-slot kind. */
static void
w_check(walk_t *w, int32_t from_top, velo_vm_kind_t expect, const char *what)
{
    velo_vm_kind_t top = w_peek_slot(w, from_top);
    velo_vm_kind_t have = top == VELO_VM_KIND_HI ? w_peek(w, from_top) : top;
    if (kind_width(expect) == 2 && top != VELO_VM_KIND_HI) {
        w_fail(w,
               "%s is a one-slot %s but the arm reads a two-slot %s "
               "(missing WIDEN)",
               what, velo_lang_vm_kind_name(have),
               velo_lang_vm_kind_name(expect));
        return;
    }
    if (kind_width(expect) == 1 && top == VELO_VM_KIND_HI) {
        w_fail(w,
               "%s is a two-slot %s but the arm reads a one-slot %s "
               "(missing NARROW)",
               what, velo_lang_vm_kind_name(have),
               velo_lang_vm_kind_name(expect));
        return;
    }
    if (!velo_lang_vm_kind_admits(expect, have)) {
        w_fail(w, "%s is %s but the arm reads it as %s", what,
               velo_lang_vm_kind_name(have), velo_lang_vm_kind_name(expect));
    }
}

/* Pop ONE value, checked against @p expect (its width decides the slots). */
static void
w_pop(walk_t *w, velo_vm_kind_t expect, const char *what)
{
    w_check(w, 0, expect, what);
    /* The slots the VALUE occupies, by what is there (so a width finding
     * leaves the depth where the arm's own pops would). */
    int32_t n = w->depth > 0 && w->stk[w->depth - 1] == VELO_VM_KIND_HI ? 2 : 1;
    w->depth = w->depth >= n ? w->depth - n : 0;
}

/* Pop @p n values, every one checked against @p expect. */
static void
w_pop_n(walk_t *w, int32_t n, velo_vm_kind_t expect, const char *what)
{
    for (int32_t i = 0; i < n; i++) {
        w_pop(w, expect, what);
    }
}

/* Pop @p n raw SLOTS, unchecked: the span of a dynamic call's arguments,
 * which the lane checks at the callee's first instruction. */
static void
w_pop_slots(walk_t *w, int32_t n)
{
    if (n > w->depth) {
        w_fail(w, "operand stack underflow (depth %d, %d slots popped)",
               (int)w->depth, (int)n);
        w->depth = 0;
        return;
    }
    w->depth -= n;
}

/* The result-kind row of the current instruction. A missing row is a
 * finding: a value of unknown kind has no width (S4d). */
static velo_vm_kind_t
w_rkind(walk_t *w)
{
    velo_vm_kind_t k;
    if (velo_chunk_rkind(w->ch, w->pc, &k)) {
        return k;
    }
    w_fail(w, "no result-kind row");
    return VELO_LT_ANY;
}

/* The callee of a CALL / SPAWN / GEN_* arg, or NULL (no program). */
static const velo_lang_function_t *
w_fn(const walk_t *w, int32_t idx)
{
    if (w->program == NULL || idx < 0 || (size_t)idx >= w->program->count) {
        return NULL;
    }
    return &w->program->functions[idx];
}

/* The i-th parameter's slot kind of @p fn (ANY when unrecorded). */
static velo_vm_kind_t
fn_param_kind(const velo_lang_function_t *fn, int32_t i)
{
    if (fn == NULL || i < 0 || (size_t)i >= fn->chunk.nparam_types) {
        return VELO_LT_ANY;
    }
    return kind_of_type(fn->chunk.param_types[i]);
}

/* @p fn's return slot kind: its full return type's when recorded, else the
 * baked ret_kind (the slot kind of the same type). */
static velo_vm_kind_t
fn_ret_kind(const velo_lang_function_t *fn)
{
    if (fn == NULL) {
        return VELO_LT_ANY;
    }
    if (fn->chunk.ret_type != NULL) {
        return kind_of_type(fn->chunk.ret_type);
    }
    return (velo_vm_kind_t)fn->chunk.ret_kind;
}

/* Pop @p argc call arguments checked against @p fn's parameters (the last
 * argument is on top), and cross-check the callee's recorded parameter
 * SLOTS against what the parameter types occupy. */
static void
w_pop_args(walk_t *w, const velo_lang_function_t *fn, int32_t argc)
{
    int32_t slots = 0;
    for (int32_t i = argc - 1; i >= 0; i--) {
        velo_vm_kind_t pk = fn_param_kind(fn, i);
        w_pop(w, pk, "a call argument");
        slots += kind_width(pk);
    }
    if (fn != NULL && (size_t)slots != fn->chunk.param_slots) {
        w_fail(w,
               "the callee's parameters occupy %zu slots, its argument "
               "types %d",
               fn->chunk.param_slots, (int)slots);
    }
}

/* ------------------------------------------------------------------------ */
/* Successors                                                                */
/* ------------------------------------------------------------------------ */

static void
w_enqueue(walk_t *w, size_t pc)
{
    if (!w->inwork[pc]) {
        w->inwork[pc] = 1;
        w->work[w->nwork++] = (uint32_t)pc;
    }
}

/* Merge the working state into @p target's and enqueue it on a change. */
static void
w_succ(walk_t *w, size_t target)
{
    if (w->oom) {
        return;
    }
    if (target >= w->ch->count) {
        w_fail(w, "jump target %zu is past the end (%zu)", target,
               w->ch->count);
        return;
    }
    wstate_t *s = &w->st[target];
    size_t n = (size_t)w->depth + w->nlocals;
    if (s->depth < 0) {
        s->k = w_state_alloc(w, n > 0 ? n : 1);
        if (s->k == NULL) {
            w->oom = true;
            return;
        }
        s->wr = w_state_alloc(w, w->nwords * sizeof *s->wr);
        if (s->wr == NULL) {
            w->oom = true;
            return;
        }
        s->depth = w->depth;
        memcpy(s->k, w->stk, (size_t)w->depth);
        memcpy(s->k + w->depth, w->loc, w->nlocals);
        memcpy(s->wr, w->wr, w->nwords * sizeof *s->wr);
        w_enqueue(w, target);
        return;
    }
    if (s->depth != w->depth) {
        w_fail(w, "reaches %zu at depth %d, which was reached at depth %d",
               target, (int)w->depth, (int)s->depth);
        return;
    }
    bool changed = false;
    for (size_t i = 0; i < (size_t)w->depth; i++) {
        velo_vm_kind_t j = kind_join(s->k[i], w->stk[i]);
        if (j != s->k[i]) {
            s->k[i] = j;
            changed = true;
        }
    }
    for (size_t i = 0; i < w->nlocals; i++) {
        velo_vm_kind_t j = kind_join(s->k[w->depth + i], w->loc[i]);
        if (j != s->k[w->depth + i]) {
            s->k[w->depth + i] = j;
            changed = true;
        }
    }
    /* THE MEET of the definitely-written sets is the intersection: a slot
     * is written at a join only when it is written on EVERY path into it. */
    for (size_t i = 0; i < w->nwords; i++) {
        uint64_t m = s->wr[i] & w->wr[i];
        if (m != s->wr[i]) {
            s->wr[i] = m;
            changed = true;
        }
    }
    if (changed) {
        w_enqueue(w, target);
    }
}

/* Load pc's state into the working buffers. */
static bool
w_load(walk_t *w, size_t pc)
{
    wstate_t *s = &w->st[pc];
    if (s->depth < 0 || !w_reserve(w, (size_t)s->depth + 1)) {
        return false;
    }
    w->pc = pc;
    w->depth = s->depth;
    memcpy(w->stk, s->k, (size_t)s->depth);
    memcpy(w->loc, s->k + s->depth, w->nlocals);
    memcpy(w->wr, s->wr, w->nwords * sizeof *w->wr);
    return true;
}

/* ------------------------------------------------------------------------ */
/* The transfer function: one rule per opcode row                            */
/* ------------------------------------------------------------------------ */

/* The container kind packed in a FOR_ITER / IN / MAKE_* arg's high byte. */
static velo_vm_kind_t
arg_kind(int32_t arg)
{
    return (velo_vm_kind_t)VELO_CONTAINER_KIND(arg);
}

/* FOR_ITER's element kind for a container of static kind @p ck: fixed by
 * the arm for a range / str / bytes / File, the compiler's row otherwise. */
static velo_vm_kind_t
iter_elem(walk_t *w, velo_vm_kind_t ck)
{
    switch (ck) {
    case VELO_LT_RANGE:
    case VELO_LT_BYTES:
        return VELO_LT_INT;
    case VELO_LT_STRING:
    case VELO_LT_FILE:
        return VELO_LT_STRING;
    default:
        return w_rkind(w);
    }
}

/* The slot kind a native row's fixed return kind names, or ANY (SAME_NUM,
 * PARK: the compiler's row decides). Cross-checked against that row. */
static velo_vm_kind_t
native_ret_kind(velo_nat_ret_t rk)
{
    switch (rk) {
    case VELO_NAT_RET_INT:
        return VELO_LT_INT;
    case VELO_NAT_RET_FLOAT:
        return VELO_LT_FLOAT;
    case VELO_NAT_RET_STR:
        return VELO_LT_STRING;
    case VELO_NAT_RET_BOOL:
        return VELO_LT_BOOL;
    case VELO_NAT_RET_NONE:
        return VELO_LT_NONE;
    case VELO_NAT_RET_FILE:
        return VELO_LT_FILE;
    case VELO_NAT_RET_SOCKET:
        return VELO_LT_SOCKET;
    case VELO_NAT_RET_CHAR:
        return VELO_LT_CHAR;
    case VELO_NAT_RET_ARRAY:
    case VELO_NAT_RET_DECLARED_ARRAY:
        return VELO_LT_ARRAY;
    case VELO_NAT_RET_BYTES:
        return VELO_LT_BYTES;
    case VELO_NAT_RET_RECV: /* a Set or a Dict: the call's argument */
        return VELO_LT_ANY;
    case VELO_NAT_RET_FILE_EU:
    case VELO_NAT_RET_SOCKET_EU:
    case VELO_NAT_RET_INT_EU_IO:
        return VELO_LT_ERRUNION;
    default:
        /* SAME_NUM, PARK, and the INT/FLOAT_EU_STR conversions (a union only
         * for a str argument): the compiler's row decides. */
        return VELO_LT_ANY;
    }
}

/* The TLS step's operands, bottom first (the ONE arity + kind table; the
 * VM's TLS_STEP arm reads it too, vm_ops_io.inc). A
 * session / context handle is an `@extern` handle: its bare HANDLE slot. */
int32_t
velo_lang_vm_tls_step_shape(int pk, velo_lang_type_kind_t out[4])
{
    switch ((velo_nat_park_t)pk) {
    case VELO_NAT_PARK_TLS_ACCEPT: /* ctx handle, Socket */
        out[0] = VELO_LT_HANDLE;
        out[1] = VELO_LT_SOCKET;
        return 2;
    case VELO_NAT_PARK_TLS_CONNECT: /* ctx handle, Socket, host str */
        out[0] = VELO_LT_HANDLE;
        out[1] = VELO_LT_SOCKET;
        out[2] = VELO_LT_STRING;
        return 3;
    case VELO_NAT_PARK_TLS_HANDSHAKE: /* conn handle */
        out[0] = VELO_LT_HANDLE;
        return 1;
    case VELO_NAT_PARK_TLS_READ: /* conn handle, max int */
        out[0] = VELO_LT_HANDLE;
        out[1] = VELO_LT_INT;
        return 2;
    case VELO_NAT_PARK_TLS_WRITE: /* conn handle, data str */
        out[0] = VELO_LT_HANDLE;
        out[1] = VELO_LT_STRING;
        return 2;
    case VELO_NAT_PARK_NONE:
    default:
        return 0;
    }
}

/* A binary scalar op: pops two of @p in, pushes @p out. */
static void
w_binop(walk_t *w, velo_vm_kind_t in, velo_vm_kind_t out)
{
    w_pop(w, in, "the right operand");
    w_pop(w, in, "the left operand");
    w_push(w, out);
}

/* A unary scalar op in place: the top must be @p in, becomes @p out. */
static void
w_unop(walk_t *w, velo_vm_kind_t in, velo_vm_kind_t out)
{
    w_pop(w, in, "the operand");
    w_push(w, out);
}

/* The DEFINITELY-WRITTEN set: one bit per local SLOT, set when
 * every path from the chunk's entry to here passed a STORE / STORE_W of the
 * slot (or the slot is bound before the first instruction by contract,
 * w_entry_written). A frame's locals block is zeroed (vm.c's
 * frame_block_init), so a LOAD of a slot no path wrote does not crash: it
 * reads the zero -- None, 0, False -- whatever the row's kind, a silent
 * wrong value (the class: a second row of one class read on the
 * paths that skipped its binding). The walk is a forward MUST analysis on
 * the same worklist as the kinds: the meet at a join is the intersection
 * (w_succ), a STORE is the only gen, nothing kills. */
static void
wr_set(uint64_t *wr, size_t slot)
{
    wr[slot / 64] |= (uint64_t)1 << (slot % 64);
}

static bool
wr_has(const uint64_t *wr, size_t slot)
{
    return ((wr[slot / 64] >> (slot % 64)) & 1U) != 0;
}

/* A local row's kind, with its bounds checked (ANY + a finding past them).
 * A HI row named directly is a finding too: a LOAD / STORE names a value's
 * FIRST slot. */
static velo_vm_kind_t
w_row_kind(walk_t *w, int32_t arg, const char *what)
{
    if (arg < 0 || (size_t)arg >= w->nlocals) {
        w_fail(w, "local slot %d out of range", (int)arg);
        return VELO_LT_ANY;
    }
    velo_vm_kind_t rk = w->ch->locals[arg].slot_kind;
    if (rk == VELO_VM_KIND_HI) {
        w_fail(w, "%s names local slot %d, the HI half of a cell", what,
               (int)arg);
    }
    return rk;
}

/* Apply instruction @p pc's rule to the working state and merge the result
 * into every successor. Returns false when the walk must stop (OOM). */
static bool
w_step(walk_t *w)
{
    const velo_chunk_t *ch = w->ch;
    const velo_instr_t *in = &ch->code[w->pc];
    int32_t arg = in->arg;
    size_t next = w->pc + 1;
    bool falls = true; /* the fall-through successor */

    switch ((velo_opcode_t)in->op) {
    /* ---- stack ---------------------------------------------------- */
    case VELO_OP_CONST:
        if (arg < 0 || (size_t)arg >= ch->nconsts) {
            w_fail(w, "const index %d out of range", (int)arg);
            w_push(w, VELO_LT_INT);
        } else {
            /* every chunk bakes the column (no unchecked
             * chunk is left whose constants have no kind) */
            if (ch->const_kinds == NULL) {
                w_fail(w, "CONST: the chunk has no constant-kind column");
            }
            velo_vm_kind_t ck =
                ch->const_kinds != NULL ? ch->const_kinds[arg] : VELO_LT_ANY;
            if (kind_is_cell(ck)) {
                w_fail(w, "const %d claims a cell kind %s", (int)arg,
                       velo_lang_vm_kind_name(ck));
                ck = VELO_LT_NONE;
            }
            w_push(w, ck);
        }
        break;
    case VELO_OP_LOAD:
    case VELO_OP_LOAD_W: {
        bool wide = in->op == VELO_OP_LOAD_W;
        velo_vm_kind_t rk = w_row_kind(w, arg, "LOAD");
        if (arg >= 0 && (size_t)arg < w->nlocals) {
            velo_vm_kind_t have = w->loc[arg];
            if (kind_is_cell(rk) != wide) {
                w_fail(w, "%s of local %d, a %s row", wide ? "LOAD_W" : "LOAD",
                       (int)arg, velo_lang_vm_kind_name(rk));
            }
            if (wide && (size_t)arg + 1 < w->nlocals &&
                w->loc[arg + 1] != VELO_VM_KIND_HI) {
                w_fail(w, "LOAD_W of local %d, whose HI twin is %s", (int)arg,
                       velo_lang_vm_kind_name(w->loc[arg + 1]));
            }
            w_push(w, have == VELO_VM_KIND_HI ? VELO_VM_KIND_MIXED : have);
        } else {
            w_push(w, wide ? VELO_LT_ANY : VELO_VM_KIND_MIXED);
        }
        break;
    }
    case VELO_OP_STORE:
    case VELO_OP_STORE_W: {
        bool wide = in->op == VELO_OP_STORE_W;
        velo_vm_kind_t rk = w_row_kind(w, arg, "STORE");
        if (arg < 0 || (size_t)arg >= w->nlocals) {
            w_pop(w, wide ? K_WIDE : K_BARE, "the stored value");
            break;
        }
        if (kind_is_cell(rk) != wide) {
            w_fail(w, "%s into local %d, a %s row", wide ? "STORE_W" : "STORE",
                   (int)arg, velo_lang_vm_kind_name(rk));
        }
        /* The row is the slot's static truth: every store into it was
         * admitted (a cell row holds the cell, whatever variant went in). */
        w_pop(w, rk, "the stored value");
        w->loc[arg] = rk;
        wr_set(w->wr, (size_t)arg);
        if (kind_is_cell(rk) && (size_t)arg + 1 < w->nlocals) {
            w->loc[arg + 1] = VELO_VM_KIND_HI;
            wr_set(w->wr, (size_t)arg + 1); /* STORE_W writes the pair */
        }
        break;
    }
    case VELO_OP_POP:
        w_pop(w, K_BARE, "the discarded value");
        break;
    case VELO_OP_POP_RANGE:
        w_pop(w, VELO_LT_RANGE, "the discarded range");
        break;
    case VELO_OP_POP_W:
        w_pop(w, K_WIDE, "the discarded cell");
        break;
    case VELO_OP_DUP: {
        w_check(w, 0, K_BARE, "the duplicated value");
        velo_vm_kind_t k = w_peek(w, 0);
        w_push(w, kind_is_cell(k) ? VELO_VM_KIND_MIXED : k);
        break;
    }
    case VELO_OP_DUP2: {
        w_check(w, 1, K_BARE, "the duplicated pair's first value");
        w_check(w, 0, K_BARE, "the duplicated pair's second value");
        velo_vm_kind_t a = w_peek(w, 1);
        velo_vm_kind_t b = w_peek(w, 0);
        w_push(w, kind_is_cell(a) ? VELO_VM_KIND_MIXED : a);
        w_push(w, kind_is_cell(b) ? VELO_VM_KIND_MIXED : b);
        break;
    }
    case VELO_OP_WIDEN: {
        /* A bare value of the arg's bare kind becomes the pair of its cell
         * kind: the one place a value gains its tag. */
        velo_vm_kind_t bk = (velo_vm_kind_t)VELO_WIDEN_BARE(arg);
        velo_vm_kind_t ck = (velo_vm_kind_t)VELO_WIDEN_CELL(arg);
        if (kind_is_cell(bk) || bk >= VELO_LT_KIND_COUNT) {
            w_fail(w, "WIDEN from a %s", velo_lang_vm_kind_name(bk));
        }
        if (!kind_is_cell(ck)) {
            w_fail(w, "WIDEN into a %s", velo_lang_vm_kind_name(ck));
            ck = VELO_LT_ANY;
        }
        w_pop(w, bk, "the widened value");
        w_push(w, ck);
        break;
    }
    case VELO_OP_NARROW: {
        /* The unwrap: a cell's payload read back as the arg's bare kind
         * (the `!` ok value, a matched variant, a narrowed read: the tests
         * before it proved the variant). Legal only on a cell. */
        velo_vm_kind_t bk = (velo_vm_kind_t)arg;
        if (kind_is_cell(bk) || bk >= VELO_LT_KIND_COUNT) {
            w_fail(w, "NARROW to a %s", velo_lang_vm_kind_name(bk));
            bk = VELO_VM_KIND_MIXED;
        }
        w_pop(w, K_WIDE, "the narrowed cell");
        w_push(w, bk);
        break;
    }
    /* ---- scalar --------------------------------------------------- */
    case VELO_OP_ADD_INT:
    case VELO_OP_SUB_INT:
    case VELO_OP_MUL_INT:
    case VELO_OP_FLOORDIV_INT:
    case VELO_OP_MOD_INT:
    case VELO_OP_POW_INT:
    case VELO_OP_BITAND_INT:
    case VELO_OP_BITOR_INT:
    case VELO_OP_BITXOR_INT:
    case VELO_OP_SHL_INT:
    case VELO_OP_SHR_INT:
        w_binop(w, VELO_LT_INT, VELO_LT_INT);
        break;
    case VELO_OP_EQ_INT:
    case VELO_OP_NE_INT:
    case VELO_OP_LT_INT:
    case VELO_OP_LE_INT:
    case VELO_OP_GT_INT:
    case VELO_OP_GE_INT:
        w_binop(w, VELO_LT_INT, VELO_LT_BOOL);
        break;
    case VELO_OP_NEG_INT:
    case VELO_OP_BITNOT_INT:
        w_unop(w, VELO_LT_INT, VELO_LT_INT);
        break;
    case VELO_OP_EQ_STR:
    case VELO_OP_NE_STR:
    case VELO_OP_LT_STR:
    case VELO_OP_LE_STR:
    case VELO_OP_GT_STR:
    case VELO_OP_GE_STR:
        w_binop(w, VELO_LT_STRING, VELO_LT_BOOL);
        break;
    case VELO_OP_CONCAT_STR:
    case VELO_OP_APPEND_STR:
        w_binop(w, VELO_LT_STRING, VELO_LT_STRING);
        break;
    case VELO_OP_REPEAT_STR:
        if (arg == 1) { /* `n * s` */
            w_pop(w, VELO_LT_STRING, "the repeated str");
            w_pop(w, VELO_LT_INT, "the repeat count");
        } else {
            w_pop(w, VELO_LT_INT, "the repeat count");
            w_pop(w, VELO_LT_STRING, "the repeated str");
        }
        w_push(w, VELO_LT_STRING);
        break;
    case VELO_OP_CONCAT_STR_N:
        w_pop_n(w, arg, VELO_LT_STRING, "a concatenated str");
        w_push(w, VELO_LT_STRING);
        break;
    case VELO_OP_EQ_REF:
    case VELO_OP_NE_REF:
        w_binop(w, K_REF, VELO_LT_BOOL);
        break;
    case VELO_OP_ADD_FLOAT:
    case VELO_OP_SUB_FLOAT:
    case VELO_OP_MUL_FLOAT:
    case VELO_OP_DIV_FLOAT:
    case VELO_OP_FLOORDIV_FLOAT:
    case VELO_OP_MOD_FLOAT:
    case VELO_OP_POW_FLOAT:
        w_binop(w, VELO_LT_FLOAT, VELO_LT_FLOAT);
        break;
    case VELO_OP_EQ_FLOAT:
    case VELO_OP_NE_FLOAT:
    case VELO_OP_LT_FLOAT:
    case VELO_OP_LE_FLOAT:
    case VELO_OP_GT_FLOAT:
    case VELO_OP_GE_FLOAT:
        w_binop(w, VELO_LT_FLOAT, VELO_LT_BOOL);
        break;
    case VELO_OP_NEG_FLOAT:
        w_unop(w, VELO_LT_FLOAT, VELO_LT_FLOAT);
        break;
    case VELO_OP_ROUND_ND:
        w_pop(w, VELO_LT_INT, "the digit count");
        w_pop(w, VELO_LT_FLOAT, "the rounded float");
        w_push(w, VELO_LT_FLOAT);
        break;
    case VELO_OP_I2F:
        w_unop(w, VELO_LT_INT, VELO_LT_FLOAT);
        break;
    case VELO_OP_B2I:
        w_unop(w, VELO_LT_BOOL, VELO_LT_INT);
        break;
    /* ---- control -------------------------------------------------- */
    case VELO_OP_JUMP:
        w_succ(w, (size_t)arg);
        falls = false;
        break;
    case VELO_OP_JUMP_IF_FALSE_BOOL:
        w_pop(w, VELO_LT_BOOL, "the condition");
        w_succ(w, (size_t)arg);
        break;
    case VELO_OP_FOR_ITER: {
        /* [iterable, (version,) idx] stays (VELO_FOR_ITER_SLOTS); the
         * continue edge pushes the element, the exit edge pops the slots and
         * jumps. */
        velo_vm_kind_t ck = (velo_vm_kind_t)VELO_FOR_ITER_KIND(arg);
        int32_t nslots = VELO_FOR_ITER_SLOTS(VELO_FOR_ITER_KIND(arg));
        w_check(w, 0, VELO_LT_INT, "the iteration index");
        if (nslots == 3) {
            w_check(w, 1, VELO_LT_INT, "the iterated collection's version");
        }
        w_check(w, nslots - 1, ck, "the iterable");
        velo_vm_kind_t elem = iter_elem(w, ck);
        /* The arg's width bit is what the arm pushes at;
         * the row must agree. */
        if (VELO_FOR_ITER_WIDE(arg) != kind_is_cell(elem)) {
            w_fail(w, "FOR_ITER's arg says the element is %s, its row %s",
                   VELO_FOR_ITER_WIDE(arg) ? "two slots" : "one slot",
                   velo_lang_vm_kind_name(elem));
        }
        int32_t saved = w->depth;
        w->depth = saved >= nslots ? saved - nslots : 0;
        w_succ(w, (size_t)VELO_CONTAINER_COUNT(arg));
        w->depth = saved;
        w_push(w, elem);
        break;
    }
    /* ---- call ----------------------------------------------------- */
    case VELO_OP_CALL: {
        const velo_lang_function_t *fn = w_fn(w, arg);
        if (fn == NULL) {
            w_fail(w, "call target %d does not resolve", (int)arg);
            break;
        }
        if ((in->flags & VELO_INSTR_LL_DESTS) != 0) {
            /* the regions of the callee's destination parameters */
            int32_t nd = 0;
            for (unsigned b = fn->chunk.ll_dests; b != 0; b &= b - 1) {
                nd++;
            }
            if (nd == 0) {
                w_fail(w, "a destination call of a callee with none");
            }
            w_pop_n(w, nd, VELO_LT_INT, "a destination call's region");
        }
        w_pop_args(w, fn, fn->arity);
        w_push(w, fn_ret_kind(fn));
        break;
    }
    case VELO_OP_CALL_METHOD: {
        /* Dynamic dispatch: the callee is a runtime choice, so the
         * arguments are consumed as the SLOTS the descriptor records (the
         * lane checks them at the callee's first instruction); the result
         * is the compiler's row. The receiver is the struct pointer (a cell
         * receiver was NARROWed to its object, or None). */
        if (arg < 0 || (size_t)arg >= ch->nmcalls) {
            w_fail(w, "method-call descriptor %d out of range", (int)arg);
            break;
        }
        int32_t slots = ch->mcalls[arg].argslots;
        if (slots < 1) {
            w_fail(w, "method-call descriptor %d records %d slots", (int)arg,
                   (int)slots);
            slots = 1;
        }
        w_pop_slots(w, slots - 1);
        w_pop(w, K_REF, "the receiver");
        w_push(w, w_rkind(w));
        break;
    }
    /* ---- containers ----------------------------------------------- */
    case VELO_OP_MAKE_LIST:
        w_pop_n(w, VELO_CONTAINER_COUNT(arg), arg_kind(arg), "a list element");
        w_push(w, VELO_LT_LIST);
        break;
    case VELO_OP_MAKE_TUPLE: {
        size_t n = VELO_TUPLE_ARITY(arg);
        size_t off = VELO_TUPLE_OFFSET(arg);
        if (n > 0 && off + n > ch->ntuple_kinds) {
            w_fail(w,
                   "MAKE_TUPLE: no position-kind row for its %zu "
                   "position(s)",
                   n);
        }
        for (size_t i = n; i > 0; i--) {
            velo_vm_kind_t pk =
                off + i - 1 < ch->ntuple_kinds
                    ? (velo_vm_kind_t)ch->tuple_kinds[off + i - 1]
                    : VELO_LT_ANY;
            w_pop(w, pk, "a tuple position");
        }
        w_push(w, VELO_LT_TUPLE);
        break;
    }
    case VELO_OP_CHARS:
        w_unop(w, VELO_LT_STRING, arg == 1 ? VELO_LT_ERRUNION : VELO_LT_LIST);
        break;
    case VELO_OP_BYTES_FROM_LIST:
        w_unop(w, VELO_LT_LIST, VELO_LT_BYTES);
        break;
    case VELO_OP_BYTES_HEX:
        w_unop(w, VELO_LT_BYTES, VELO_LT_STRING);
        break;
    case VELO_OP_DECODE_UTF8:
        w_unop(w, VELO_LT_BYTES, arg == 1 ? VELO_LT_ERRUNION : VELO_LT_STRING);
        break;
    case VELO_OP_LIST_POP: {
        w_pop(w, VELO_LT_LIST, "the list");
        velo_vm_kind_t pk = w_rkind(w);
        if ((velo_vm_kind_t)arg != pk) {
            w_fail(w, "LIST_POP's arg says %s, its row %s",
                   velo_lang_vm_kind_name((velo_vm_kind_t)arg),
                   velo_lang_vm_kind_name(pk));
        }
        w_push(w, pk);
        break;
    }
    case VELO_OP_LIST_CONCAT:
        w_pop(w, VELO_LT_LIST, "the right list");
        w_pop(w, VELO_LT_LIST, "the left list");
        w_push(w, VELO_LT_LIST);
        break;
    case VELO_OP_LIST_REPEAT:
        if (arg == 1) { /* `n * xs` */
            w_pop(w, VELO_LT_LIST, "the repeated list");
            w_pop(w, VELO_LT_INT, "the repeat count");
        } else {
            w_pop(w, VELO_LT_INT, "the repeat count");
            w_pop(w, VELO_LT_LIST, "the repeated list");
        }
        w_push(w, VELO_LT_LIST);
        break;
    case VELO_OP_LIST_POP_AT: {
        w_pop(w, VELO_LT_INT, "the index");
        w_pop(w, VELO_LT_LIST, "the list");
        velo_vm_kind_t pk = w_rkind(w);
        if ((velo_vm_kind_t)arg != pk) {
            w_fail(w, "LIST_POP_AT's arg says %s, its row %s",
                   velo_lang_vm_kind_name((velo_vm_kind_t)arg),
                   velo_lang_vm_kind_name(pk));
        }
        w_push(w, pk);
        break;
    }
    case VELO_OP_SPLIT:
        if ((arg & 2) != 0) {
            w_pop(w, VELO_LT_INT, "the maxsplit");
        }
        w_pop(w, VELO_LT_STRING, "the separator");
        w_pop(w, VELO_LT_STRING, "the string");
        w_push(w, VELO_LT_LIST);
        break;
    case VELO_OP_SPLITLINES:
        w_unop(w, VELO_LT_STRING, VELO_LT_LIST);
        break;
    case VELO_OP_DICT_VIEW:
        w_unop(w, VELO_LT_DICT, VELO_LT_LIST);
        break;
    case VELO_OP_COPY: {
        /* x.copy(): the receiver's kind in, the SAME kind out (a cell kind
         * keeps its two slots). */
        velo_vm_kind_t ck = (velo_vm_kind_t)arg;
        w_pop(w, ck, "the receiver");
        w_push(w, ck);
        break;
    }
    case VELO_OP_DEEPCOPY: {
        /* x.deepcopy(): the receiver's TYPE row in, a value of
         * that type's kind out. */
        int32_t row = VELO_DEEPCOPY_ROW(arg);
        if ((size_t)row >= ch->nprint_types) {
            w_fail(w, "DEEPCOPY: no type row %d", (int)row);
        }
        velo_vm_kind_t dk = (size_t)row < ch->nprint_types
                                ? kind_of_type(ch->print_types[row])
                                : VELO_LT_ANY;
        w_pop(w, dk, "the receiver");
        w_push(w, dk);
        break;
    }
    case VELO_OP_DICT_DEL:
        w_pop(w,
              VELO_KEY_SLOTS(arg) == 2 ? (velo_vm_kind_t)VELO_LT_OPTIONAL
                                       : K_BARE,
              "the key");
        w_pop(w, VELO_LT_DICT, "the dict");
        break;
    case VELO_OP_DICT_POP:
    case VELO_OP_DICT_POP_OR:
    case VELO_OP_SET_POP: {
        /* The popped value is pushed at the site's kind; the arg carries it
         * for the arm's width and the row must agree (DICT_GET's rule). */
        velo_vm_kind_t rk = w_rkind(w);
        velo_vm_kind_t ak = (velo_vm_kind_t)VELO_KEY_ARG_LOW(arg);
        if (rk != ak) {
            w_fail(w, "%s's arg says %s, its row %s", velo_op_name(in->op),
                   velo_lang_vm_kind_name(ak), velo_lang_vm_kind_name(rk));
        }
        if (in->op == VELO_OP_DICT_POP_OR) {
            w_pop(w, rk, "the default");
        }
        if (in->op != VELO_OP_SET_POP) {
            w_pop(w,
                  VELO_KEY_SLOTS(arg) == 2 ? (velo_vm_kind_t)VELO_LT_OPTIONAL
                                           : K_BARE,
                  "the key");
        }
        w_pop(w, in->op == VELO_OP_SET_POP ? VELO_LT_SET : VELO_LT_DICT,
              in->op == VELO_OP_SET_POP ? "the set" : "the dict");
        w_push(w, rk);
        break;
    }
    case VELO_OP_DICT_POPITEM:
        w_unop(w, VELO_LT_DICT,
               VELO_TUPLE_ARITY(arg) == 0 ? VELO_LT_LIST : VELO_LT_TUPLE);
        break;
    /* ---- shared collections (vm_ops_shared.inc) ------------------- */
    case VELO_OP_SHARED_NEW:
        w_push(w, arg != 0 ? VELO_LT_SHARED_SET : VELO_LT_SHARED_DICT);
        break;
    case VELO_OP_SHARED_OF:
        w_unop(w, VELO_LT_DICT, VELO_LT_SHARED_DICT);
        break;
    case VELO_OP_SHARED_COPY:
        if (VELO_SHARED_COPY_IS_LIST(arg)) {
            w_unop(w, VELO_LT_SHARED_LIST, VELO_LT_LIST);
        } else if (VELO_SHARED_COPY_IS_SET(arg)) {
            w_unop(w, VELO_LT_SHARED_SET, VELO_LT_SET);
        } else {
            w_unop(w, VELO_LT_SHARED_DICT, VELO_LT_DICT);
        }
        break;
    case VELO_OP_SHARED_GET:
        w_pop(w, K_BARE, "the key");
        w_pop(w, VELO_LT_SHARED_DICT, "the shared Dict");
        w_push(w, (velo_vm_kind_t)arg);
        break;
    case VELO_OP_SHARED_GET_OR:
    case VELO_OP_SHARED_SETDEFAULT:
        w_pop(w, (velo_vm_kind_t)arg, "the default");
        w_pop(w, K_BARE, "the key");
        w_pop(w, VELO_LT_SHARED_DICT, "the shared Dict");
        w_push(w, (velo_vm_kind_t)arg);
        break;
    case VELO_OP_SHARED_HAS:
        w_pop(w, K_BARE, "the key");
        w_pop(w, K_BARE, "the shared collection");
        w_push(w, VELO_LT_BOOL);
        break;
    case VELO_OP_SHARED_LIST_HAS:
        w_pop(w, K_BARE, "the needle");
        w_pop(w, VELO_LT_SHARED_LIST, "the shared List");
        w_push(w, VELO_LT_BOOL);
        break;
    case VELO_OP_SHARED_LIST_SLICE:
        if (VELO_SHARED_SLICE_HAS_HI(arg)) {
            w_pop(w, VELO_LT_INT, "the stop bound");
        }
        if (VELO_SHARED_SLICE_HAS_LO(arg)) {
            w_pop(w, VELO_LT_INT, "the start bound");
        }
        w_pop(w, VELO_LT_SHARED_LIST, "the shared List");
        w_push(w, VELO_LT_LIST);
        break;
    case VELO_OP_SHARED_LEN:
        w_pop(w, K_BARE, "the shared collection");
        w_push(w, VELO_LT_INT);
        break;
    case VELO_OP_SHARED_STORE:
    case VELO_OP_SHARED_UPDATE:
        w_pop(w, K_BARE, "the value");
        w_pop(w, K_BARE, "the key");
        if ((velo_opcode_t)in->op == VELO_OP_SHARED_UPDATE &&
            VELO_SHARED_UPDATE_IS_LIST(arg)) {
            w_pop(w, VELO_LT_SHARED_LIST, "the shared List");
        } else {
            w_pop(w, VELO_LT_SHARED_DICT, "the shared Dict");
        }
        break;
    case VELO_OP_SHARED_BULK: {
        int src = VELO_SHARED_BULK_SRC(arg);
        w_pop(w,
              src == VELO_SHARED_BULK_SRC_SET    ? VELO_LT_SET
              : src == VELO_SHARED_BULK_SRC_DICT ? VELO_LT_DICT
                                                 : VELO_LT_LIST,
              "the bulk op's source");
        velo_lang_type_kind_t dst = VELO_LT_SHARED_DICT;
        if (VELO_SHARED_BULK_OP(arg) == VELO_SHARED_BULK_EXTEND) {
            if (src != VELO_SHARED_BULK_SRC_LIST) {
                w_fail(w, "a shared List's extend takes a List source");
            }
            dst = VELO_LT_SHARED_LIST;
        } else if (src == VELO_SHARED_BULK_SRC_SET ||
                   src == VELO_SHARED_BULK_SRC_LIST) {
            dst = VELO_LT_SHARED_SET;
        }
        w_pop(w, dst, "the shared collection");
        break;
    }
    case VELO_OP_SHARED_ADD:
        w_pop(w, K_BARE, "the element");
        w_pop(w, VELO_LT_SHARED_SET, "the shared Set");
        break;
    case VELO_OP_SHARED_REMOVE:
        w_pop(w, K_BARE, "the key");
        w_pop(w, arg != 0 ? VELO_LT_SHARED_SET : VELO_LT_SHARED_DICT,
              "the shared collection");
        break;
    case VELO_OP_SHARED_LIST_NEW:
        w_push(w, VELO_LT_SHARED_LIST);
        break;
    case VELO_OP_SERVED_NEW:
        w_push(w, VELO_LT_SERVED_DICT);
        break;
    case VELO_OP_SERVED_OF:
        w_pop(w, VELO_LT_DICT, "the Dict to copy in");
        w_push(w, VELO_LT_SERVED_DICT);
        break;
    case VELO_OP_SERVED: {
        int nops = velo_lang_served_operands(
            (velo_lang_served_op_t)VELO_SERVED_OP(arg));
        if (nops == 3) {
            w_pop(w, K_BARE, "the value");
        }
        if (nops >= 2) {
            w_pop(w, K_BARE, "the key");
        }
        w_pop(w, VELO_LT_SERVED_DICT, "the served Dict");
        w_push(w, (velo_vm_kind_t)VELO_SERVED_KIND(arg));
        break;
    }
    case VELO_OP_SHARED_LIST_GET:
        w_pop(w, K_BARE, "the index");
        w_pop(w, VELO_LT_SHARED_LIST, "the shared List");
        w_push(w, (velo_vm_kind_t)arg);
        break;
    case VELO_OP_SHARED_LIST_SET:
        w_pop(w, K_BARE, "the value");
        w_pop(w, K_BARE, "the index");
        w_pop(w, VELO_LT_SHARED_LIST, "the shared List");
        break;
    case VELO_OP_SHARED_LIST_APPEND:
        w_pop(w, K_BARE, "the value");
        w_pop(w, VELO_LT_SHARED_LIST, "the shared List");
        break;
    case VELO_OP_SHARED_LIST_POP:
        w_unop(w, VELO_LT_SHARED_LIST, (velo_vm_kind_t)arg);
        break;
    case VELO_OP_TXN_BEGIN:
        w_pop(w, K_BARE, "the shared collection");
        break;
    case VELO_OP_TXN_COMMIT:
        w_push(w, VELO_LT_BOOL);
        break;
    case VELO_OP_TXN_ABORT:
        break;
    case VELO_OP_DICT_GET:
    case VELO_OP_DICT_SETDEFAULT: {
        /* The default IS the result on the missing-key path (the arm hands
         * it back as pushed), so it is consumed at the result's kind -- the
         * rule that found the un-widened int default (§R7 outcome 10). The
         * arg carries that kind for the arm's width; the row must agree. */
        velo_vm_kind_t rk = w_rkind(w);
        velo_vm_kind_t ak = (velo_vm_kind_t)VELO_KEY_ARG_LOW(arg);
        if (rk != ak) {
            w_fail(w, "%s's arg says %s, its row %s", velo_op_name(in->op),
                   velo_lang_vm_kind_name(ak), velo_lang_vm_kind_name(rk));
        }
        w_pop(w, rk, "the default");
        w_pop(w,
              VELO_KEY_SLOTS(arg) == 2 ? (velo_vm_kind_t)VELO_LT_OPTIONAL
                                       : K_BARE,
              "the key");
        w_pop(w, VELO_LT_DICT, "the dict");
        w_push(w, rk);
        break;
    }
    case VELO_OP_MAKE_DICT: {
        int32_t n = VELO_DICT_COUNT(arg);
        velo_vm_kind_t kk = (velo_vm_kind_t)VELO_DICT_KEY_KIND(arg);
        velo_vm_kind_t vk = (velo_vm_kind_t)VELO_DICT_VALUE_KIND(arg);
        for (int32_t i = 0; i < n; i++) {
            w_pop(w, vk, "a dict value");
            w_pop(w, kk, "a dict key");
        }
        w_push(w, VELO_LT_DICT);
        break;
    }
    case VELO_OP_MAKE_SET:
        w_pop_n(w, VELO_CONTAINER_COUNT(arg), arg_kind(arg), "a set element");
        w_push(w, VELO_LT_SET);
        break;
    case VELO_OP_SET_FROM_LIST:
        w_unop(w, VELO_LT_LIST, VELO_LT_SET);
        break;
    case VELO_OP_MAKE_CHAN:
        if (arg == VELO_CHAN_CAP_ON_STACK) {
            w_pop(w, VELO_LT_INT, "a channel capacity");
        }
        w_push(w, VELO_LT_CHAN);
        break;
    case VELO_OP_MAKE_RANGE:
        w_pop_n(w, VELO_MAKE_RANGE_ARGC(arg), VELO_LT_INT, "a range bound");
        w_push(w, VELO_LT_RANGE);
        break;
    /* ---- access --------------------------------------------------- */
    case VELO_OP_COW_LOCAL: {
        /* privatises a local in place: no kind changes -- but the arm reads
         * and writes the slot by the baked TYPE's kind, which must be the
         * row's */
        int32_t cslot = VELO_COW_LOCAL_SLOT(arg);
        size_t coff = (size_t)VELO_COW_LOCAL_OFFSET(arg);
        if (cslot < 0 || (size_t)cslot >= ch->nlocals ||
            coff >= ch->nprint_types) {
            w_fail(w, "COW_LOCAL names local %d / type %zu out of range",
                   (int)cslot, coff);
            break;
        }
        velo_vm_kind_t ck = kind_of_type(ch->print_types[coff]);
        if (ck != ch->locals[cslot].slot_kind) {
            w_fail(w, "COW_LOCAL's type says %s, local %d's row %s",
                   velo_lang_vm_kind_name(ck), (int)cslot,
                   velo_lang_vm_kind_name(ch->locals[cslot].slot_kind));
        }
        break;
    }
    case VELO_OP_COW_VALUE: {
        if ((size_t)arg >= ch->nprint_types) {
            w_fail(w, "COW_VALUE: no type row %d", (int)arg);
        }
        velo_vm_kind_t pk = (size_t)arg < ch->nprint_types
                                ? kind_of_type(ch->print_types[arg])
                                : VELO_LT_ANY;
        w_check(w, 0, pk, "the value to privatise");
        break;
    }
    case VELO_OP_INDEX: {
        velo_vm_kind_t bk = (velo_vm_kind_t)VELO_INDEX_BASE(arg);
        velo_vm_kind_t ek = (velo_vm_kind_t)VELO_INDEX_ELEM(arg);
        w_pop(w,
              bk != VELO_LT_DICT         ? K_INTLIKE
              : VELO_KEY_SLOTS(arg) == 2 ? (velo_vm_kind_t)VELO_LT_OPTIONAL
                                         : K_BARE,
              "the index");
        w_pop(w, bk, "the indexed base");
        velo_vm_kind_t pk = iter_elem(w, bk == VELO_LT_FILE ? VELO_LT_ANY : bk);
        /* The arg's element kind is the width the arm pushes at;
         * it must be the row's / the fixed element's. */
        if (ek != pk) {
            w_fail(w, "INDEX's arg says the element is %s, the site says %s",
                   velo_lang_vm_kind_name(ek), velo_lang_vm_kind_name(pk));
        }
        w_push(w, pk);
        break;
    }
    case VELO_OP_SET_INDEX: {
        velo_vm_kind_t bk = (velo_vm_kind_t)VELO_STORE_LOW(arg);
        w_pop(w, (velo_vm_kind_t)VELO_STORE_VALUE_KIND(arg),
              "the stored element");
        w_pop(w,
              bk != VELO_LT_DICT         ? K_INTLIKE
              : VELO_KEY_SLOTS(arg) == 2 ? (velo_vm_kind_t)VELO_LT_OPTIONAL
                                         : K_BARE,
              "the index");
        w_pop(w, bk, "the indexed base");
        break;
    }
    case VELO_OP_SLICE: {
        velo_vm_kind_t bk = (velo_vm_kind_t)VELO_SLICE_KIND(arg);
        if (VELO_SLICE_HAS_STEP(arg)) {
            w_pop(w, K_INTLIKE, "the slice step");
        }
        if (VELO_SLICE_HAS_STOP(arg)) {
            w_pop(w, K_INTLIKE, "the slice stop");
        }
        if (VELO_SLICE_HAS_START(arg)) {
            w_pop(w, K_INTLIKE, "the slice start");
        }
        w_pop(w, bk, "the sliced base");
        velo_lang_value_kind_t bt;
        w_push(w, bk < VELO_LT_KIND_COUNT &&
                          velo_lang_slot_bare_tag((velo_lang_type_kind_t)bk,
                                                  &bt) &&
                          bt == VELO_LANG_STRING
                      ? bk
                      : VELO_LT_LIST);
        break;
    }
    /* ---- chan ----------------------------------------------------- */
    case VELO_OP_CHAN_SEND:
        w_pop(w, arg_kind(arg), "the sent value");
        w_pop(w, VELO_LT_CHAN, "the channel");
        w_push(w, VELO_LT_NONE);
        break;
    case VELO_OP_CHAN_RECV:
    case VELO_OP_CHAN_RECV_CALL:
        w_pop(w, VELO_LT_CHAN, "the channel");
        w_push(w, arg_kind(arg));
        break;
    case VELO_OP_CHAN_RECV_TIMED:
        w_pop(w, VELO_LT_INT, "the recv timeout");
        w_pop(w, VELO_LT_CHAN, "the channel");
        w_push(w, w_rkind(w));
        break;
    case VELO_OP_CHAN_CLOSE:
        w_pop(w, VELO_LT_CHAN, "the channel");
        w_push(w, VELO_LT_NONE);
        break;
    case VELO_OP_CHAN_FOR_NEXT: {
        /* [chan] stays. Delivered: pushes [elem, true]; closed: pops the
         * channel, pushes [false]. The bool's value picks the edge, so the
         * following JUMP_IF_FALSE_BOOL is walked HERE as one construct:
         * its target gets the closed shape, its fall-through the delivered
         * one (§R7's "What the walker cannot prove", gap (iv)). */
        w_check(w, 0, VELO_LT_CHAN, "the channel");
        if (next >= ch->count ||
            ch->code[next].op != VELO_OP_JUMP_IF_FALSE_BOOL) {
            w_fail(w, "CHAN_FOR_NEXT is not followed by its "
                      "JUMP_IF_FALSE_BOOL");
            break;
        }
        int32_t saved = w->depth;
        w->depth = saved >= 1 ? saved - 1 : 0; /* closed: the channel popped */
        w_succ(w, (size_t)ch->code[next].arg);
        w->depth = saved;
        w_push(w, arg_kind(arg)); /* delivered: the element */
        /* ...and the flag the folded branch pops, one slot above it. */
        w_reach(w, (size_t)w->depth + 1);
        w_succ(w, next + 1);
        falls = false;
        break;
    }
    case VELO_OP_CHAN_ASK:
        w_pop(w, arg_kind(arg), "the asked value");
        w_pop(w, VELO_LT_CHAN, "the request channel");
        w_push(w, w_rkind(w));
        break;
    case VELO_OP_CHAN_ASK_TIMED:
        w_pop(w, VELO_LT_INT, "the ask timeout");
        w_pop(w, (velo_vm_kind_t)VELO_CHAN_ASK_TIMED_KIND(arg),
              "the asked value");
        w_pop(w, VELO_LT_CHAN, "the request channel");
        w_push(w, w_rkind(w));
        break;
    case VELO_OP_CHAN_REPLY:
        w_pop(w, arg_kind(arg), "the reply");
        w_pop(w, VELO_LT_CHAN, "the request channel");
        w_push(w, VELO_LT_NONE);
        break;
    case VELO_OP_CHAN_RX_OWNER:
        w_pop(w, VELO_LT_CHAN, "the minted channel");
        w_push(w, VELO_LT_CHAN);
        break;
    case VELO_OP_CHAN_REBIND:
        /* The binding's hold index: an int row, read and written in place
         * (its zeroed first read means "no hold yet"). */
        if (w_row_kind(w, arg, "CHAN_REBIND") != VELO_LT_INT) {
            w_fail(w, "CHAN_REBIND's hold index is not an int row");
        }
        w_pop(w, VELO_LT_CHAN, "the received channel");
        w_push(w, VELO_LT_CHAN);
        break;
    /* ---- funcval -------------------------------------------------- */
    case VELO_OP_MAKE_CLOSURE: {
        const velo_lang_function_t *fn = w_fn(w, arg >> 8);
        int32_t nc = arg & 0xFF;
        const velo_lang_struct_layout_t *cly =
            fn != NULL ? fn->capture_layout : NULL;
        if (nc > 0 && (cly == NULL || (uint32_t)nc > cly->nfields)) {
            w_fail(w,
                   "MAKE_CLOSURE: %d capture(s) but no capture layout "
                   "for them",
                   (int)nc);
        }
        for (int32_t i = nc - 1; i >= 0; i--) {
            velo_vm_kind_t ck = cly != NULL && (uint32_t)i < cly->nfields
                                    ? (velo_vm_kind_t)cly->kinds[i]
                                    : VELO_LT_ANY;
            w_pop(w, ck, "a captured value");
        }
        w_push(w, VELO_LT_FUNC);
        break;
    }
    case VELO_OP_CALL_VALUE:
        /* The callee is a runtime value: its arguments are the SLOTS the
         * arg records (the lane checks them at the callee's pc 0). */
        w_pop_slots(w, VELO_CALL_VALUE_SLOTS(arg));
        w_pop(w, VELO_LT_FUNC, "the function value");
        w_push(w, w_rkind(w));
        break;
    case VELO_OP_EXTERN_CALL: {
        /* The descriptor's velo-facing argument kinds (the one walk
         * extern_marshal makes, velo_lang_extern_arg_kinds); the result is
         * the compiler's row. */
        velo_lang_type_kind_t xk[VELO_EXTERN_MAX_PARAMS];
        size_t nx = 0;
        int32_t ext = VELO_EXTERN_INDEX(arg);
        if (w->program != NULL && ext >= 0 &&
            (size_t)ext < w->program->nexterns) {
            nx = velo_lang_extern_arg_kinds(&w->program->externs[ext], xk);
        }
        int32_t argc = VELO_EXTERN_ARGC(arg);
        if ((size_t)argc != nx) {
            w_fail(w, "extern call pushes %d arguments, the binding takes %zu",
                   (int)argc, nx);
            w_pop_slots(w, argc);
        } else {
            for (size_t i = nx; i > 0; i--) {
                w_pop(w, (velo_vm_kind_t)xk[i - 1], "an extern argument");
            }
        }
        velo_vm_kind_t xr = w_rkind(w);
        if (kind_is_cell(xr)) {
            /* An extern produces no cell (a handle is its bare
             * HANDLE slot; the arm pushes bare, vm_push_extern_result). */
            w_fail(w, "an extern call's result row is the cell kind %s",
                   velo_lang_vm_kind_name(xr));
        }
        w_push(w, xr);
        break;
    }
    case VELO_OP_SPAWN_MODULE: {
        /* A coroutine `@extern`'s argument kinds are int / float / bool /
         * str / chan (velo_module_arg_kind_t): one slot each, popped at the
         * binding's kind (the arm hands the slot to the module ABI by it). */
        int32_t ci = VELO_EXTERN_INDEX(arg);
        int32_t cargc = VELO_EXTERN_ARGC(arg);
        const velo_lang_coro_desc_t *coro =
            w->program != NULL && ci >= 0 && (size_t)ci < w->program->ncoros
                ? &w->program->coros[ci]
                : NULL;
        for (int32_t i = cargc - 1; i >= 0; i--) {
            velo_vm_kind_t ak = K_BARE;
            if (coro != NULL && i < 16) {
                switch ((velo_module_arg_kind_t)coro->param_kinds[i]) {
                case VELO_MODULE_ARG_FLOAT:
                    ak = VELO_LT_FLOAT;
                    break;
                case VELO_MODULE_ARG_BOOL:
                    ak = VELO_LT_BOOL;
                    break;
                case VELO_MODULE_ARG_STR:
                    ak = VELO_LT_STRING;
                    break;
                case VELO_MODULE_ARG_CHAN:
                    ak = VELO_LT_CHAN;
                    break;
                case VELO_MODULE_ARG_INT:
                default:
                    ak = K_INTLIKE;
                    break;
                }
            }
            w_pop(w, ak, "a coroutine argument");
        }
        w_push(w, VELO_LT_NONE);
        break;
    }
    case VELO_OP_RETURN:
    case VELO_OP_RETURN_W: {
        /* The returned value against the chunk's own return kind; a
         * generator's `return` leaves the instance, not a value. */
        bool wide = in->op == VELO_OP_RETURN_W;
        velo_vm_kind_t rk = ch->is_generator ? K_BARE
                            : ch->ret_type != NULL
                                ? kind_of_type(ch->ret_type)
                                : (velo_vm_kind_t)ch->ret_kind;
        if (!ch->is_generator && ch->ret_wide != wide) {
            w_fail(w, "%s in a chunk whose return is %s",
                   wide ? "RETURN_W" : "RETURN",
                   ch->ret_wide ? "two slots" : "one slot");
        }
        w_pop(w, rk, "the returned value");
        falls = false;
        break;
    }
    /* ---- async ---------------------------------------------------- */
    case VELO_OP_SLEEP:
        w_pop(w, VELO_LT_INT, "the sleep duration");
        break;
    case VELO_OP_SET_PRIORITY:
        w_pop(w, VELO_LT_INT, "the priority band");
        break;
    case VELO_OP_COOP_TICK:
        break;
    case VELO_OP_DOMAIN_OPEN:
        if (VELO_DOMAIN_HAS_MEMORY(arg)) {
            w_pop(w, VELO_LT_INT, "the Domain memory budget");
        }
        if (VELO_DOMAIN_HAS_SESSION(arg)) {
            w_pop(w, VELO_LT_INT, "the Domain session id");
        }
        if (VELO_DOMAIN_HAS_DEADLINE(arg)) {
            w_pop(w, VELO_LT_INT, "the Domain deadline");
        }
        break;
    case VELO_OP_SPAWN: {
        const velo_lang_function_t *fn = w_fn(w, VELO_SPAWN_FN(arg));
        if (fn == NULL) {
            w_fail(w, "spawn target %d does not resolve",
                   (int)VELO_SPAWN_FN(arg));
            break;
        }
        w_pop_args(w, fn, fn->arity);
        if (VELO_SPAWN_HAS_PRIORITY(arg)) {
            w_pop(w, VELO_LT_INT, "the spawn priority");
        }
        w_push(w, VELO_LT_FUTURE);
        break;
    }
    case VELO_OP_AWAIT: {
        w_pop(w, VELO_LT_FUTURE, "the awaited future");
        velo_vm_kind_t rk = w_rkind(w);
        if (rk != VELO_AWAIT_KIND(arg)) {
            w_fail(w, "AWAIT's arg says %s, its row %s",
                   velo_lang_vm_kind_name(VELO_AWAIT_KIND(arg)),
                   velo_lang_vm_kind_name(rk));
        }
        w_push(w, rk);
        break;
    }
    case VELO_OP_SELECT_ARM:
        w_pop(w, VELO_LT_INT, "the select timeout");
        break;
    case VELO_OP_SELECT_TRY: {
        /* Not ready: the future is popped, fall through. Ready: popped,
         * its value pushed, jump to the arm body. */
        w_pop(w, VELO_LT_FUTURE, "the case's future");
        velo_vm_kind_t vk = w_rkind(w);
        int32_t saved = w->depth;
        w_push(w, vk);
        w_succ(w, (size_t)arg);
        w->depth = saved; /* the not-ready edge has no value */
        break;
    }
    case VELO_OP_SELECT_WAIT:
        w_succ(w, (size_t)arg); /* the timeout body */
        break;
    case VELO_OP_DOMAIN_JOIN:
    case VELO_OP_DOMAIN_CANCEL:
    case VELO_OP_CANCEL_JOIN:
        break;
    case VELO_OP_CANCEL_END:
        falls = false;
        break;
    case VELO_OP_SELECT_READABLE:
        w_pop(w, VELO_LT_SOCKET, "the readable handle");
        w_succ(w, (size_t)arg);
        break;
    case VELO_OP_SELECT_READABLE_TLS:
        w_pop(w, VELO_LT_HANDLE, "the TLS session handle");
        w_succ(w, (size_t)arg);
        break;
    case VELO_OP_SELECT_RECV: {
        /* As SELECT_TRY over a channel: the value only on the taken edge. */
        w_pop(w, VELO_LT_CHAN, "the recv arm's channel");
        velo_vm_kind_t vk = w_rkind(w);
        int32_t saved = w->depth;
        w_push(w, vk);
        w_succ(w, (size_t)arg);
        w->depth = saved;
        break;
    }
    /* ---- scope ---------------------------------------------------- */
    case VELO_OP_SCOPE_MARK:
    case VELO_OP_SCOPE_REWIND:
    case VELO_OP_LL_ADOPT:
        break;
    case VELO_OP_LL_COPY:
        w_pop(w, VELO_LT_STRING, "the str a long-lived store keeps");
        w_push(w, VELO_LT_STRING);
        break;
    case VELO_OP_LL_CONCAT:
        w_pop_n(w, VELO_LL_LOW(arg), VELO_LT_STRING,
                "a long-lived concatenated str");
        w_push(w, VELO_LT_STRING);
        break;
    case VELO_OP_LL_DEST:
        if (arg >= 0 && w_row_kind(w, arg, "LL_DEST") != VELO_LT_INT) {
            w_fail(w, "LL_DEST forwards local %d, no INT row", (int)arg);
        }
        w_push(w, VELO_LT_INT);
        break;
    case VELO_OP_SCOPE_CARRY: {
        /* the row the following SCOPE_REWIND puts a fresh copy back into */
        velo_vm_kind_t rk = w_row_kind(w, arg, "SCOPE_CARRY");
        if (rk != VELO_LT_STRING && rk != VELO_LT_BYTES &&
            rk != VELO_LT_FUTURE) {
            w_fail(w, "SCOPE_CARRY of local %d, a %s row", (int)arg,
                   velo_lang_vm_kind_name(rk));
        }
        break;
    }
    /* ---- debug ---------------------------------------------------- */
    case VELO_OP_HALT:        /* the implicit None return */
    case VELO_OP_UNREACHABLE: /* a total match's fall-through: faults */
        falls = false;
        break;
    case VELO_OP_BREAK:
        /* Never compiled: a debugger patches it at run time, after the
         * walk. */
        w_fail(w, "BREAK in a freshly compiled chunk");
        falls = false;
        break;
    /* ---- struct / native ------------------------------------------ */
    case VELO_OP_CALL_NATIVE: {
        int32_t argc = VELO_NATIVE_ARGC(arg);
        size_t off = VELO_NATIVE_OFFSET(arg);
        const velo_lang_native_t *nf =
            velo_lang_native_at(VELO_NATIVE_INDEX(arg));
        if (argc > 0 && (ch->native_arg_kinds == NULL ||
                         off + (size_t)argc > ch->nnative_arg_kinds)) {
            /* the VM refuses such a site at run time (CALL_NATIVE) */
            w_fail(w,
                   "CALL_NATIVE: no argument-kind row for its %d "
                   "argument(s)",
                   (int)argc);
        }
        for (int32_t i = argc - 1; i >= 0; i--) {
            velo_vm_kind_t ak =
                ch->native_arg_kinds != NULL &&
                        off + (size_t)i < ch->nnative_arg_kinds
                    ? (velo_vm_kind_t)ch->native_arg_kinds[off + (size_t)i]
                    : VELO_LT_ANY;
            w_pop(w, ak, "a native argument");
        }
        velo_vm_kind_t rk = w_rkind(w);
        velo_vm_kind_t fixed =
            nf != NULL ? native_ret_kind(nf->ret_kind) : VELO_LT_ANY;
        if (fixed != VELO_LT_ANY && rk != VELO_LT_ANY &&
            !velo_lang_vm_kind_admits(rk, fixed)) {
            w_fail(w, "native '%s' returns %s but the call site records %s",
                   nf->name, velo_lang_vm_kind_name(fixed),
                   velo_lang_vm_kind_name(rk));
        }
        w_push(w, rk);
        break;
    }
    case VELO_OP_MAKE_STRING:
        w_push(w, VELO_LT_STRING);
        break;
    case VELO_OP_MAKE_STRUCT:
    case VELO_OP_LL_MAKE_STRUCT: {
        if (in->op == VELO_OP_LL_MAKE_STRUCT) {
            arg = VELO_LL_LOW(arg); /* the layout; its region rides above */
        }
        const velo_lang_struct_layout_t *ly =
            arg >= 0 && (size_t)arg < ch->nslayouts ? ch->slayouts[arg] : NULL;
        if (ly == NULL) {
            w_fail(w, "layout %d out of range", (int)arg);
            break;
        }
        for (uint32_t i = ly->nfields; i > 0; i--) {
            w_pop(w, (velo_vm_kind_t)ly->kinds[i - 1], "a constructor field");
        }
        w_push(w, VELO_LT_STRUCT);
        break;
    }
    case VELO_OP_GET_FIELD:
        w_pop(w, VELO_LT_STRUCT, "the field's object");
        w_push(w, arg_kind(arg));
        break;
    case VELO_OP_SET_FIELD:
        w_pop(w, arg_kind(arg), "the stored field");
        w_pop(w, VELO_LT_STRUCT, "the field's object");
        break;
    case VELO_OP_EXTERN_VIEW: {
        w_pop(w, VELO_LT_HANDLE, "the extern handle");
        velo_extern_ctype_t ct = (velo_extern_ctype_t)(arg & 0xFF);
        w_push(w, ct == VELO_EXTERN_F32 || ct == VELO_EXTERN_F64 ? VELO_LT_FLOAT
                  : ct == VELO_EXTERN_STR ? VELO_LT_STRING
                                          : VELO_LT_INT);
        break;
    }
    /* ---- gen ------------------------------------------------------ */
    case VELO_OP_GEN_MAKE: {
        const velo_lang_function_t *fn = w_fn(w, arg);
        if (fn == NULL) {
            w_fail(w, "generator %d does not resolve", (int)arg);
            break;
        }
        w_pop_args(w, fn, (int32_t)fn->chunk.nparam_types);
        w_push(w, VELO_VM_KIND_GEN);
        break;
    }
    case VELO_OP_GEN_NEXT: {
        /* [gen] stays. Value: pushes the element. Exhausted: pops the
         * instance, jumps to the target. Failed (a fallible pull, the
         * target is the propagate guard): pops the instance, pushes the
         * error value (a bare struct, which the propagate block WIDENs),
         * jumps to the GUARD's target -- the flag is set only here and read
         * only there (vm_ops_gen.inc), so the guard itself is a
         * pass-through below (named gap (iii)). */
        w_check(w, 0, VELO_VM_KIND_GEN, "the generator instance");
        velo_vm_kind_t elem = w_rkind(w);
        velo_vm_kind_t inst = w_peek(w, 0);
        size_t target = (size_t)arg;
        int32_t saved = w->depth;
        w->depth = saved >= 1 ? saved - 1 : 0;
        w_succ(w, target); /* exhausted: the guard (if any) falls through */
        if (target < ch->count &&
            ch->code[target].op == VELO_OP_GEN_JUMP_IF_FAILED) {
            /* Failed: the guard runs at THIS depth (its map row is
             * VELO_VM_KIND_MAP_GUARD, unchecked) and jumps. */
            w_push(w, VELO_LT_STRUCT); /* the error value, in the instance's
                                          slot */
            w_succ(w, (size_t)ch->code[target].arg);
            w->depth--;
        }
        w->depth = saved;
        if (saved > 0) {
            w->stk[saved - 1] = inst; /* the value edge keeps the instance */
        }
        w_push(w, elem);
        break;
    }
    case VELO_OP_GEN_YIELD:
        w_pop(w, (velo_vm_kind_t)ch->gen_elem_kind, "the yielded value");
        break;
    case VELO_OP_GEN_FREE:
        w_pop(w, VELO_VM_KIND_GEN, "the freed instance");
        break;
    case VELO_OP_GEN_JUMP_IF_FAILED:
        break; /* pass-through: see GEN_NEXT */
    case VELO_OP_GEN_COLLECT: {
        const velo_lang_function_t *fn = w_fn(w, arg);
        if (fn == NULL) {
            w_fail(w, "generator %d does not resolve", (int)arg);
            break;
        }
        w_pop_args(w, fn, (int32_t)fn->chunk.nparam_types);
        /* The collected list -- or, for a FALLIBLE generator, its `List[T]
         * ! E`, which only the call site's row knows. */
        w_push(w, w_rkind(w));
        break;
    }
    case VELO_OP_FOR_VAL: {
        w_check(w, 0, VELO_LT_INT, "the iteration index");
        w_check(w, 1, VELO_LT_INT, "the iterated dict's version");
        w_check(w, 2, VELO_LT_DICT, "the iterated dict");
        velo_vm_kind_t vk = w_rkind(w);
        if ((velo_vm_kind_t)VELO_INDEX_ELEM(arg) != vk) {
            w_fail(w, "FOR_VAL's arg says the value is %s, its row %s",
                   velo_lang_vm_kind_name((velo_vm_kind_t)VELO_INDEX_ELEM(arg)),
                   velo_lang_vm_kind_name(vk));
        }
        w_push(w, vk);
        break;
    }
    /* ---- tensor --------------------------------------------------- */
    case VELO_OP_ARRAY_NEW:
        w_pop_n(w, (arg >> 8) & 0xFF, VELO_LT_INT, "a shape extent");
        w_push(w, VELO_LT_ARRAY);
        break;
    case VELO_OP_TENSOR_INDEX:
        w_pop_n(w, (uint8_t)arg, VELO_LT_INT, "a tensor index");
        w_pop(w, VELO_LT_ARRAY, "the indexed tensor");
        w_push(w, w_rkind(w));
        break;
    case VELO_OP_TENSOR_INDEX_SET:
        w_pop(w, (velo_vm_kind_t)VELO_STORE_VALUE_KIND(arg),
              "the stored element");
        w_pop_n(w, (uint8_t)arg, VELO_LT_INT, "a tensor index");
        w_pop(w, VELO_LT_ARRAY, "the indexed tensor");
        break;
    case VELO_OP_TENSOR_INDEX_PEEK: {
        uint8_t nd = (uint8_t)arg;
        for (uint8_t k = 0; k < nd; k++) {
            w_check(w, k, VELO_LT_INT, "a tensor index");
        }
        w_check(w, nd, VELO_LT_ARRAY, "the indexed tensor");
        w_push(w, w_rkind(w));
        break;
    }
    case VELO_OP_TENSOR_ROW:
    case VELO_OP_TENSOR_RESHAPE:
        w_pop_n(w, (uint8_t)arg, VELO_LT_INT, "a tensor extent or index");
        w_pop(w, VELO_LT_ARRAY, "the tensor");
        w_push(w, VELO_LT_ARRAY);
        break;
    case VELO_OP_TENSOR_TRANSPOSE:
    case VELO_OP_TENSOR_RELU:
    case VELO_OP_TENSOR_ABS:
    case VELO_OP_TENSOR_UNARYFN:
        w_unop(w, VELO_LT_ARRAY, VELO_LT_ARRAY);
        break;
    case VELO_OP_TENSOR_SLICE:
        if (arg != 0) {
            w_pop(w, VELO_LT_INT, "the slice step");
        }
        w_pop(w, VELO_LT_INT, "the slice stop");
        w_pop(w, VELO_LT_INT, "the slice start");
        w_pop(w, VELO_LT_ARRAY, "the sliced tensor");
        w_push(w, VELO_LT_ARRAY);
        break;
    case VELO_OP_TENSOR_BINOP:
    case VELO_OP_TENSOR_MATMUL:
        w_binop(w, VELO_LT_ARRAY, VELO_LT_ARRAY);
        break;
    case VELO_OP_TENSOR_BINOP_SCALAR: {
        /* The scalar's class rides the arg: float, or an
         * int-like (the compiler's B2I turned a bool into its int). */
        bool s_right = VELO_TENSOR_SCALAR_RIGHT(arg);
        velo_vm_kind_t sk =
            VELO_TENSOR_SCALAR_FLOAT(arg) ? VELO_LT_FLOAT : K_INTLIKE;
        w_pop(w, s_right ? sk : VELO_LT_ARRAY, "the right operand");
        w_pop(w, s_right ? VELO_LT_ARRAY : sk, "the left operand");
        w_push(w, VELO_LT_ARRAY);
        break;
    }
    case VELO_OP_TENSOR_SUM:
    case VELO_OP_TENSOR_MEAN:
        w_pop(w, VELO_LT_ARRAY, "the reduced tensor");
        w_push(w, w_rkind(w));
        break;
    case VELO_OP_TENSOR_REDUCE_AXIS:
        w_pop(w, VELO_LT_INT, "the axis");
        w_pop(w, VELO_LT_ARRAY, "the reduced tensor");
        w_push(w, VELO_LT_ARRAY);
        break;
    case VELO_OP_TENSOR_LAYER_NORM:
        w_pop(w, VELO_LT_FLOAT, "eps");
        w_pop(w, VELO_LT_ARRAY, "the shift");
        w_pop(w, VELO_LT_ARRAY, "the scale");
        w_pop(w, VELO_LT_ARRAY, "the tensor");
        w_push(w, VELO_LT_ARRAY);
        break;
    case VELO_OP_TENSOR_RMS_NORM:
        w_pop(w, VELO_LT_FLOAT, "eps");
        w_pop(w, VELO_LT_ARRAY, "the scale");
        w_pop(w, VELO_LT_ARRAY, "the tensor");
        w_push(w, VELO_LT_ARRAY);
        break;
    case VELO_OP_TENSOR_TAKE:
        w_pop(w, VELO_LT_LIST, "the ids");
        w_pop(w, VELO_LT_ARRAY, "the tensor");
        w_push(w, VELO_LT_ARRAY);
        break;
    case VELO_OP_TENSOR_MAX:
        w_pop(w, VELO_LT_ARRAY, "the tensor");
        w_push(w, w_rkind(w));
        break;
    case VELO_OP_TENSOR_TOP_K:
        w_pop(w, VELO_LT_INT, "k");
        w_pop(w, VELO_LT_ARRAY, "the tensor");
        w_push(w, VELO_LT_LIST);
        break;
    case VELO_OP_TENSOR_NORMALIZE:
        w_pop(w, VELO_LT_FLOAT, "eps");
        w_pop(w, VELO_LT_ARRAY, "the tensor");
        w_push(w, VELO_LT_ARRAY);
        break;
    case VELO_OP_TENSOR_SOFTMAX:
        w_pop(w, arg != 0 ? VELO_LT_INT : VELO_LT_BOOL,
              arg != 0 ? "the axis" : "the causal flag");
        w_pop(w, arg != 0 ? VELO_LT_BOOL : VELO_LT_INT,
              arg != 0 ? "the causal flag" : "the axis");
        w_pop(w, VELO_LT_ARRAY, "the tensor");
        w_push(w, VELO_LT_ARRAY);
        break;
    case VELO_OP_TENSOR_FUSE_TEST:
        for (int32_t i = 0; i < arg; i++) {
            w_check(w, i, VELO_LT_ARRAY, "a fused leaf");
        }
        w_push(w, VELO_LT_BOOL);
        break;
    case VELO_OP_TENSOR_FUSED_BINOP: {
        const velo_fuse_recipe_t *r =
            arg >= 0 && (size_t)arg < ch->nfuse_recipes ? &ch->fuse_recipes[arg]
                                                        : NULL;
        if (r == NULL) {
            w_fail(w, "fuse recipe %d out of range", (int)arg);
            break;
        }
        w_pop_n(w, (int32_t)r->nleaves, VELO_LT_ARRAY, "a fused leaf");
        /* each broadcast scalar at the chain's class (the recipe's cached
         * dtype class, which the arm decodes by; soundness review S1) */
        w_pop_n(w, (int32_t)r->nscalars,
                r->is_float ? VELO_LT_FLOAT : K_INTLIKE, "a broadcast scalar");
        w_push(w, VELO_LT_ARRAY);
        break;
    }
    /* ---- io ------------------------------------------------------- */
    case VELO_OP_IO_READ:
        if (arg == 3) {
            w_pop(w, VELO_LT_INT, "the read size");
            w_pop(w, VELO_LT_FILE, "the File");
            w_push(w, VELO_LT_STRING);
            break;
        }
        w_unop(w, VELO_LT_FILE, arg == 2 ? VELO_LT_LIST : VELO_LT_STRING);
        break;
    case VELO_OP_IO_WRITE:
        w_pop(w, VELO_LT_STRING, "the written string");
        w_pop(w, VELO_LT_FILE, "the File");
        w_push(w, VELO_LT_INT);
        break;
    case VELO_OP_STR_RENDER: {
        velo_vm_kind_t rk =
            ch->print_types != NULL && (size_t)arg < ch->nprint_types
                ? kind_of_type(ch->print_types[(size_t)arg])
                : K_BARE;
        w_pop(w, rk, "the rendered value");
        w_push(w, VELO_LT_STRING);
        break;
    }
    case VELO_OP_PRINT: {
        /* Each printed value at its static type (print_types, de-box D):
         * a cell is two slots, which the arm reads by the same table. */
        if (VELO_PRINT_HAS_FLUSH(arg)) {
            w_pop(w, VELO_LT_BOOL, "the flush= value");
        }
        w_pop(w, K_FILE_OR_NONE, "the print target");
        w_pop(w, K_STR_OR_NONE, "the print end");
        w_pop(w, K_STR_OR_NONE, "the print sep");
        int32_t argc = VELO_PRINT_ARGC(arg);
        size_t off = (size_t)VELO_PRINT_OFFSET(arg);
        for (int32_t i = argc - 1; i >= 0; i--) {
            velo_vm_kind_t pk =
                ch->print_types != NULL && off + (size_t)i < ch->nprint_types
                    ? kind_of_type(ch->print_types[off + (size_t)i])
                    : K_BARE;
            w_pop(w, pk, "a printed value");
        }
        w_push(w, VELO_LT_NONE);
        break;
    }
    case VELO_OP_SOCK_ACCEPT:
        w_pop(w, VELO_LT_INT, "the accept timeout");
        w_pop(w, VELO_LT_SOCKET, "the listening Socket");
        w_push(w, w_rkind(w));
        break;
    case VELO_OP_SOCK_CONNECT:
        if (VELO_SOCK_CONNECT_HAS_TIMEOUT(arg)) {
            w_pop(w, VELO_LT_INT, "the connect timeout");
        }
        if (VELO_SOCK_CONNECT_HAS_PORT(arg)) {
            w_pop(w, VELO_LT_INT, "the connect port");
        }
        w_pop(w, VELO_LT_STRING, "the connect address");
        w_push(w, w_rkind(w));
        break;
    case VELO_OP_SOCK_RECV: {
        w_pop(w, VELO_LT_SOCKET, "the Socket");
        velo_vm_kind_t rk = w_rkind(w); /* the call site's row: a str */
        if (!velo_lang_vm_kind_admits(rk, VELO_LT_STRING)) {
            w_fail(w, "sock_recv pushes a str but the call site records %s",
                   velo_lang_vm_kind_name(rk));
        }
        w_push(w, VELO_LT_STRING);
        break;
    }
    case VELO_OP_SOCK_READ:
        if (VELO_SOCK_READ_HAS_TIMEOUT(arg)) {
            w_pop(w, VELO_LT_INT, "the read timeout");
        }
        w_pop(w, VELO_LT_INT, "the read max");
        w_pop(w, VELO_LT_SOCKET, "the Socket");
        w_push(w, w_rkind(w));
        break;
    case VELO_OP_SOCK_WRITE:
        w_pop(w, VELO_LT_INT, "the write timeout");
        w_pop(w, VELO_LT_STRING, "the written data");
        w_pop(w, VELO_LT_SOCKET, "the Socket");
        w_push(w, w_rkind(w));
        break;
    case VELO_OP_TLS_STEP: {
        velo_lang_type_kind_t tshape[4];
        int32_t n =
            velo_lang_vm_tls_step_shape(VELO_TLS_STEP_KIND(arg), tshape);
        if (n == 0) {
            w_fail(w, "bad TLS step kind %d", VELO_TLS_STEP_KIND(arg));
            break;
        }
        if (VELO_TLS_STEP_HAS_TIMEOUT(arg)) {
            w_pop(w, VELO_LT_INT, "the TLS timeout");
        }
        for (int32_t i = n - 1; i >= 0; i--) {
            w_pop(w, (velo_vm_kind_t)tshape[i], "a TLS operand");
        }
        w_push(w, w_rkind(w));
        break;
    }
    /* ---- match ---------------------------------------------------- */
    case VELO_OP_MATCH_TYPE:
        /* The subject's width rides the arg: a two-slot cell (the tag is
         * the pair's), or a bare struct pointer / None. */
        w_pop(w, VELO_MATCH_TYPE_WIDE(arg) ? K_WIDE : K_REF,
              "the matched subject");
        w_push(w, VELO_LT_BOOL);
        break;
    case VELO_OP_MATCH_SEQ:
        w_pop(w, VELO_LT_LIST, "the sequence subject");
        w_push(w, VELO_LT_BOOL);
        break;
    case VELO_OP_MATCH_HASKEY:
        w_pop(w,
              VELO_KEY_SLOTS(arg) == 2 ? (velo_vm_kind_t)VELO_LT_OPTIONAL
                                       : K_BARE,
              "the mapping key");
        w_pop(w, VELO_LT_DICT, "the mapping subject");
        w_push(w, VELO_LT_BOOL);
        break;
    case VELO_OP_IN:
        /* the key's own static kind rides the arg (a cell element of a
         * `List[Shape]` is two slots) */
        w_pop(w, (velo_vm_kind_t)VELO_IN_KEY_KIND(arg), "the membership key");
        w_pop(w, arg_kind(arg), "the container");
        w_push(w, VELO_LT_BOOL);
        break;
    case VELO_OP_EQ_VALUE: {
        /* both operands at the descriptor's container kind (the arm loads
         * them by eqd->velo__kind) */
        size_t eoff = (size_t)VELO_EQ_VALUE_OFFSET(arg);
        velo_vm_kind_t ek = eoff < ch->neq_descs && ch->eq_descs[eoff] != NULL
                                ? (velo_vm_kind_t)ch->eq_descs[eoff]->velo__kind
                                : K_BARE;
        w_pop(w, ek, "the right container");
        w_pop(w, ek, "the left container");
        w_push(w, VELO_LT_BOOL);
        break;
    }
    case VELO_OP_EQ_OPT:
        w_pop(w, (velo_vm_kind_t)VELO_LT_OPTIONAL, "the right optional");
        w_pop(w, (velo_vm_kind_t)VELO_LT_OPTIONAL, "the left optional");
        w_push(w, VELO_LT_BOOL);
        break;
    case VELO_OP_EQ_SUM:
        w_pop(w, (velo_vm_kind_t)VELO_LT_SUM, "the right sum");
        w_pop(w, (velo_vm_kind_t)VELO_LT_SUM, "the left sum");
        w_push(w, VELO_LT_BOOL);
        break;
    case VELO_OP_STR_OPT:
        w_pop(w, (velo_vm_kind_t)VELO_LT_OPTIONAL, "the optional");
        w_push(w, VELO_LT_STRING);
        break;
    case VELO_OP_TIMEOUT_OPT:
        w_pop(w, (velo_vm_kind_t)VELO_LT_OPTIONAL, "the optional timeout");
        w_push(w, VELO_LT_INT);
        break;
    case VELO_OP_EQ_OPT_PTR: {
        /* the payload's pointer kind; a None operand is its zero slot */
        velo_vm_kind_t pk = (velo_vm_kind_t)VELO_EQ_OPT_KIND(arg);
        w_pop(w, pk, "the right optional");
        w_pop(w, pk, "the left optional");
        w_push(w, VELO_LT_BOOL);
        break;
    }
    }
    if (w->oom) {
        return false;
    }
    if (falls) {
        if (next >= ch->count) {
            w_fail(w, "falls off the end of the chunk");
        } else {
            w_succ(w, next);
        }
    }
    return !w->oom;
}

/* ------------------------------------------------------------------------ */
/* One chunk                                                                 */
/* ------------------------------------------------------------------------ */

/* Seed the cancel / close LANDINGS: each runs with its park's resume state
 * (the frame is pointed at the head; nothing is popped first). Returns
 * true when a landing was newly seeded (the walk continues). */
static bool
w_seed_landings(walk_t *w)
{
    bool seeded = false;
    for (size_t i = 0; i < w->ch->ncancel_heads && !w->oom; i++) {
        const velo_cancel_head_t *h = &w->ch->cancel_heads[i];
        if (h->landing_pc == VELO_CANCEL_HEAD_END ||
            h->resume_pc >= w->ch->count || h->landing_pc >= w->ch->count) {
            continue;
        }
        if (w->st[h->resume_pc].depth < 0) {
            continue;
        }
        if (!w_load(w, h->resume_pc)) {
            continue;
        }
        w->pc = h->resume_pc;
        /* RELATIVE depth: the park's span stays beneath the landing, opaque
         * and discarded with the frame (VELO_VM_KIND_MAP_LANDING). EVERY
         * park sharing the landing merges its locals state into it (w_succ
         * re-enqueues on a change), to the fixpoint w_run loops to. */
        w->depth = 0;
        w_succ(w, h->landing_pc);
        seeded = seeded || w->nwork > 0;
    }
    /* A FAULT's landings (docs/defer-on-cancel-design.md §10): any reached
     * pc of a fault-head range may fault, with its own locals state. */
    for (size_t i = 0; i < w->ch->nfault_heads && !w->oom; i++) {
        const velo_cancel_head_t *h = &w->ch->fault_heads[i];
        size_t end = i + 1 < w->ch->nfault_heads
                         ? w->ch->fault_heads[i + 1].resume_pc
                         : w->ch->count;
        if (h->landing_pc == VELO_CANCEL_HEAD_END ||
            h->landing_pc >= w->ch->count) {
            continue;
        }
        for (size_t pc = h->resume_pc; pc < end && pc < w->ch->count; pc++) {
            if (w->st[pc].depth < 0 || !w_load(w, pc)) {
                continue;
            }
            w->pc = pc;
            w->depth = 0;
            w_succ(w, h->landing_pc);
            seeded = seeded || w->nwork > 0;
        }
    }
    return seeded;
}

static void
w_run(walk_t *w)
{
    while (!w->oom) {
        while (w->nwork > 0 && !w->oom) {
            size_t pc = w->work[--w->nwork];
            w->inwork[pc] = 0;
            if (!w_load(w, pc)) {
                continue;
            }
            (void)w_step(w);
        }
        if (!w_seed_landings(w)) {
            break;
        }
    }
}

/* Write the chunk's per-pc map from the final states. */
static bool
w_write_map(walk_t *w, velo_chunk_t *ch)
{
    size_t width = w->maxdepth + 1;
    if (w->maxdepth >= VELO_VM_KIND_MAP_GUARD) {
        /* A span deeper than the depth byte can name without colliding
         * with its markers: no map for this chunk (the lane skips it, a
         * named gap in §R7). A literal of that many elements, or a
         * chain whose operands all sit on the stack, produces one. */
        free(ch->kind_map);
        ch->kind_map = NULL;
        ch->kind_map_width = 0;
        w->unchecked += ch->count; /* counted: the lane is off here */
        return true;
    }
    uint8_t *map = malloc(ch->count > 0 ? ch->count * width : 1);
    if (map == NULL) {
        return false;
    }
    for (size_t pc = 0; pc < ch->count; pc++) {
        uint8_t *row = map + pc * width;
        if (ch->code[pc].op == VELO_OP_GEN_JUMP_IF_FAILED ||
            (pc > 0 && ch->code[pc].op == VELO_OP_JUMP_IF_FALSE_BOOL &&
             ch->code[pc - 1].op == VELO_OP_CHAN_FOR_NEXT)) {
            /* The two-shape guards: a fallible pull's propagate guard, and
             * the branch that reads CHAN_FOR_NEXT's delivered/closed flag
             * (walked as part of that opcode; the VM executes it with
             * [chan, elem, bool] or [bool] on top). */
            row[0] = VELO_VM_KIND_MAP_GUARD;
            continue;
        }
        if (w->st[pc].depth < 0) {
            row[0] = VELO_VM_KIND_MAP_UNREACHED;
            continue;
        }
        if (pc >= w->landing_floor) {
            row[0] = VELO_VM_KIND_MAP_LANDING;
            continue;
        }
        row[0] = (uint8_t)w->st[pc].depth;
        memcpy(row + 1, w->st[pc].k, (size_t)w->st[pc].depth);
    }
    free(ch->kind_map);
    ch->kind_map = map;
    ch->kind_map_width = (uint32_t)width;
    return true;
}

/* The entry's definitely-written set: the slots bound BEFORE the chunk's
 * first instruction, by contract -- ONE class today, named, never a
 * blanket (the corpus sweep found no other; a new one is a new arm here):
 *
 *  THE LEADING ROWS, `param_slots` of them (HI twins in): a task's /
 *      method's parameters (compile_one's prologue; a CALL / SPAWN /
 *      GEN_MAKE / a dunder's sub-frame / velo_lang_vm_run's entry copies
 *      them in) and a lambda's captures then parameters (compile_lambda;
 *      CALL_VALUE copies the record's slots, then the arguments). The rows
 *      velo_local_entry_t's "first_defined_at 0" category names. */
static void
w_entry_written(walk_t *w)
{
    memset(w->wr, 0, w->nwords * sizeof *w->wr);
    for (size_t i = 0; i < w->ch->param_slots && i < w->nlocals; i++) {
        wr_set(w->wr, i);
    }
}

/* After the fixpoint: every reached LOAD / LOAD_W / COW_LOCAL (the arms
 * that READ a local slot, vm_ops_scalar.inc / vm_ops_struct.inc) must read
 * a slot written on every path into it. Checked once per pc
 * over the FINAL state, so a pc the worklist visited twice reports once. */
static void
w_check_reads(walk_t *w)
{
    for (size_t pc = 0; pc < w->ch->count; pc++) {
        const wstate_t *s = &w->st[pc];
        if (s->depth < 0) {
            continue;
        }
        uint8_t op = w->ch->code[pc].op;
        int32_t slot;
        if (op == VELO_OP_LOAD || op == VELO_OP_LOAD_W) {
            slot = w->ch->code[pc].arg;
        } else if (op == VELO_OP_COW_LOCAL) {
            slot = VELO_COW_LOCAL_SLOT(w->ch->code[pc].arg);
        } else {
            continue;
        }
        if (slot < 0 || (size_t)slot >= w->nlocals) {
            continue; /* the transfer reported the range already */
        }
        if (!wr_has(s->wr, (size_t)slot)) {
            const velo_local_entry_t *r = &w->ch->locals[slot];
            w->pc = pc;
            w_fail(w,
                   "local %d (%.*s, a %s row) is read here but not written "
                   "on every path to it (an unwritten slot reads zero)",
                   (int)slot, r->len > 0 ? (int)r->len : 11,
                   r->len > 0 ? r->name : "a temporary",
                   velo_lang_vm_kind_name(r->slot_kind));
        }
    }
}

/* Walk one chunk; returns its findings (SIZE_MAX on OOM). */
static size_t
walk_chunk(const velo_lang_program_t *program, velo_chunk_t *ch,
           const char *name, uint32_t name_len, bool write_map, FILE *report,
           size_t *unchecked, size_t *state_blocks)
{
    walk_t w = {.program = program,
                .ch = ch,
                .name = name,
                .name_len = name_len,
                .report = report,
                .nlocals = ch->nlocals,
                .landing_floor = ch->count};
    const char *kmode = getenv("VELO_VM_KINDS");
    w.stats = kmode != NULL && strcmp(kmode, "stats") == 0;
    size_t n = ch->count;
    /* THE LANDING REGION: everything after the body's implicit HALT
     * (compile_one emits the cancel and close landings there -- the chain
     * bodies, the heads and their JUMPs between them). A chunk with no
     * landings ends at its HALT. */
    for (size_t i = 0; i < n; i++) {
        if (ch->code[i].op == VELO_OP_HALT) {
            w.landing_floor = i + 1;
            break;
        }
    }
    w.st = calloc(n > 0 ? n : 1, sizeof *w.st);
    w.work = calloc(n > 0 ? n : 1, sizeof *w.work);
    w.inwork = calloc(n > 0 ? n : 1, 1);
    w.loc = calloc(w.nlocals > 0 ? w.nlocals : 1, 1);
    w.nwords = w.nlocals > 0 ? (w.nlocals + 63) / 64 : 1;
    w.wr = calloc(w.nwords, sizeof *w.wr);
    if (w.st == NULL || w.work == NULL || w.inwork == NULL || w.loc == NULL ||
        w.wr == NULL || !w_reserve(&w, 16)) {
        w.oom = true;
    }
    for (size_t i = 0; i < n && !w.oom; i++) {
        w.st[i].depth = -1;
    }
    if (!w.oom && n > 0) {
        /* The entry state: an empty span; every local at its row's kind (a
         * cell row's HI twin HI), a parameter at its recorded parameter
         * type's. The parameters are the leading rows at their widths. */
        for (size_t i = 0; i < w.nlocals; i++) {
            w.loc[i] = ch->locals[i].slot_kind;
        }
        size_t slot = 0;
        for (size_t p = 0; p < ch->nparam_types && slot < w.nlocals; p++) {
            velo_vm_kind_t rk = w.loc[slot];
            if (ch->param_types[p] != NULL) {
                velo_vm_kind_t pk = kind_of_type(ch->param_types[p]);
                /* The two columns a parameter has -- its row (what the lane
                 * and the debugger read) and its param type (what a CALL's
                 * argument is checked against) -- must agree. */
                if (!velo_lang_vm_kind_admits(rk, pk) ||
                    !velo_lang_vm_kind_admits(pk, rk)) {
                    w.pc = 0;
                    w_fail(&w, "parameter %zu's row says %s, its type says %s",
                           p, velo_lang_vm_kind_name(rk),
                           velo_lang_vm_kind_name(pk));
                }
                w.loc[slot] = pk;
            }
            slot += kind_is_cell(rk) ? 2 : 1;
        }
        if (ch->nparam_types > 0 && slot != ch->param_slots) {
            w.pc = 0;
            w_fail(&w,
                   "the parameter rows occupy %zu slots, param_slots says "
                   "%zu",
                   slot, ch->param_slots);
        }
        w.depth = 0;
        w.pc = 0;
        w_entry_written(&w);
        w_succ(&w, 0);
        w_run(&w);
        if (!w.oom) {
            w_check_reads(&w);
        }
    }
    if (!w.oom && write_map && !w_write_map(&w, ch)) {
        w.oom = true;
    }
    if (!w.oom) {
        ch->max_depth = (uint32_t)w.maxdepth;
        ch->landing_depth = (uint32_t)w.landing_max;
    }
    while (w.blocks != NULL) {
        wblock_t *next = w.blocks->next;
        free(w.blocks);
        w.blocks = next;
        *state_blocks += 1;
    }
    free(w.st);
    free(w.work);
    free(w.inwork);
    free(w.loc);
    free(w.wr);
    free(w.stk);
    *unchecked += w.unchecked;
    return w.oom ? SIZE_MAX : w.findings;
}

static _Atomic size_t g_last_unchecked; /* the lane counters' posture */
static _Atomic size_t g_last_state_blocks;

size_t
velo_lang_vm_kinds_state_blocks(void)
{
    return g_last_state_blocks;
}

size_t
velo_lang_vm_kinds_unchecked(void)
{
    return g_last_unchecked;
}

size_t
velo_lang_vm_kinds_verify(const velo_lang_program_t *program,
                          velo_chunk_t *single, bool write_map, FILE *report)
{
    size_t findings = 0;
    size_t unchecked = 0;
    size_t state_blocks = 0;
    bool oom = false;
    if (program == NULL) {
        if (single == NULL) {
            return 0;
        }
        size_t f = walk_chunk(NULL, single, "<chunk>", 7, write_map, report,
                              &unchecked, &state_blocks);
        g_last_unchecked = unchecked;
        g_last_state_blocks = state_blocks;
        return f;
    }
    for (size_t i = 0; i < program->count; i++) {
        velo_lang_function_t *fn = &program->functions[i];
        size_t f = walk_chunk(program, &fn->chunk, fn->name, fn->name_len,
                              write_map, report, &unchecked, &state_blocks);
        if (f == SIZE_MAX) {
            oom = true;
            if (report != NULL) {
                fprintf(report, "velo: vm kinds: out of memory walking %.*s\n",
                        (int)fn->name_len, fn->name);
            }
            findings++;
        } else {
            findings += f;
        }
    }
    g_last_unchecked = unchecked;
    g_last_state_blocks = state_blocks;
    if (report != NULL && unchecked > 0) {
        const char *mode = getenv("VELO_VM_KINDS");
        if (mode != NULL && strcmp(mode, "stats") == 0) {
            /* The walk's blind spot, counted: a chunk too deep for a map. */
            fprintf(report,
                    "velo: vm kinds: %zu unchecked instruction(s) in %zu "
                    "function(s) (a chunk too deep for a map)\n",
                    unchecked, program->count);
        }
    }
    return oom ? SIZE_MAX : findings;
}
