    /* GENERATED FILE -- DO NOT EDIT BY HAND.
     * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
     *
     * Produced by tools/tables/expr_operands.velo.
     * See that file's own header and docs/codegen-tables.md for
     * the pattern. Included into cg_expr_operands' `switch
     * (n->kind)` in codegen_seq.c, which still hand-writes the
     * BINARY / INDEX / SLICE cases immediately after this
     * include -- those need real per-node logic this table does
     * not try to express as data.
     *
     * Regenerate: tools/check_table_gen_fresh.sh --fix
     *     <velo-binary> tools/tables/manifest.txt
     */

    /* shape: none -- no sequenceable operand (cg_expr_operands
     * returns 0 for each of these kinds). */
    case VELO_AST_PROGRAM:
    case VELO_AST_TASK_DECL:
    case VELO_AST_STRUCT_DECL:
    case VELO_AST_PROTOCOL_DECL:
    case VELO_AST_ENUM_DECL:
    case VELO_AST_SUM_DECL:
    case VELO_AST_REFINE_DECL:
    case VELO_AST_CONST_DECL:
    case VELO_AST_IMPORT:
    case VELO_AST_META:
    case VELO_AST_PARAM:
    case VELO_AST_FIELD:
    case VELO_AST_TYPE:
    case VELO_AST_BLOCK:
    case VELO_AST_LET:
    case VELO_AST_ASSIGN:
    case VELO_AST_RETURN:
    case VELO_AST_YIELD:
    case VELO_AST_FOR:
    case VELO_AST_IF:
    case VELO_AST_WHILE:
    case VELO_AST_MATCH:
    case VELO_AST_MATCH_CASE:
    case VELO_AST_PATTERN:
    case VELO_AST_BREAK:
    case VELO_AST_CONTINUE:
    case VELO_AST_PASS:
    case VELO_AST_META_IF:
    case VELO_AST_META_FOR:
    case VELO_AST_META_QUOTE:
    case VELO_AST_SLEEP:
    case VELO_AST_WITH:
    case VELO_AST_SPAWN:
    case VELO_AST_SELECT:
    case VELO_AST_CASE:
    case VELO_AST_TIMEOUT:
    case VELO_AST_READABLE:
    case VELO_AST_RECV_ARM:
    case VELO_AST_CANCEL:
    case VELO_AST_DEL:
    case VELO_AST_TRANSACTION:
    case VELO_AST_RAISE:
    case VELO_AST_EXPR_STMT:
    case VELO_AST_KWARG:
    case VELO_AST_FUNC_TYPE:
    case VELO_AST_ERRUNION_TYPE:
    case VELO_AST_OPTIONAL_TYPE:
    case VELO_AST_FAIL:
    case VELO_AST_TRYPROP:
    case VELO_AST_DEFER:
    case VELO_AST_INVARIANT:
    case VELO_AST_FSTRING:
    case VELO_AST_IDENT:
    case VELO_AST_INT:
    case VELO_AST_FLOAT:
    case VELO_AST_STRING:
    case VELO_AST_CHAR:
    case VELO_AST_BYTES:
    case VELO_AST_DURATION:
    case VELO_AST_BOOL:
    case VELO_AST_NONE:
    case VELO_AST_AWAIT:
    case VELO_AST_COMPREHENSION:
    case VELO_AST_LAMBDA:
    case VELO_AST_UNARY:
    case VELO_AST_ATTR:
    case VELO_AST_CHAIN:
    case VELO_AST_CHAIN_REF:
    case VELO_AST_COND:
    case VELO_AST_CALL:
        return 0;

    /* shape: items -- source-order pass-through of n->items (a
     * list/tuple/set/dict LITERAL; a DICT's items are already
     * k0, v0, k1, v1, ... so there is no reordering to do). */
    case VELO_AST_LIST:
    case VELO_AST_TUPLE:
    case VELO_AST_SET:
    case VELO_AST_DICT:
        for (size_t i = 0; i < n->items.count && i < cap; i++) {
            out[i] = n->items.items[i];
        }
        return n->items.count;
