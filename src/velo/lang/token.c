/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file token.c
 * @brief Token-kind names (out of line so token.h stays passive data).
 */

#include "velo/lang/token.h"

const char *
velo_token_kind_name(velo_token_kind_t kind)
{
    switch (kind) {
    case VELO_TOK_EOF:
        return "EOF";
    case VELO_TOK_NEWLINE:
        return "NEWLINE";
    case VELO_TOK_INDENT:
        return "INDENT";
    case VELO_TOK_DEDENT:
        return "DEDENT";
    case VELO_TOK_IDENT:
        return "IDENT";
    case VELO_TOK_INT:
        return "INT";
    case VELO_TOK_FLOAT:
        return "FLOAT";
    case VELO_TOK_STRING:
        return "STRING";
    case VELO_TOK_FSTRING:
        return "FSTRING";
    case VELO_TOK_RSTRING:
        return "RSTRING";
    case VELO_TOK_CHAR:
        return "CHAR";
    case VELO_TOK_BYTES:
        return "BYTES";
    case VELO_TOK_DURATION:
        return "DURATION";
    case VELO_TOK_SIZE:
        return "SIZE";
    case VELO_TOK_KW_TASK:
        return "KW_TASK";
    case VELO_TOK_KW_ASYNC:
        return "KW_ASYNC";
    case VELO_TOK_KW_STRUCT:
        return "KW_STRUCT";
    case VELO_TOK_KW_PROTOCOL:
        return "KW_PROTOCOL";
    case VELO_TOK_KW_DEF:
        return "KW_DEF";
    case VELO_TOK_KW_RETURN:
        return "KW_RETURN";
    case VELO_TOK_KW_IF:
        return "KW_IF";
    case VELO_TOK_KW_ELIF:
        return "KW_ELIF";
    case VELO_TOK_KW_ELSE:
        return "KW_ELSE";
    case VELO_TOK_KW_FOR:
        return "KW_FOR";
    case VELO_TOK_KW_IN:
        return "KW_IN";
    case VELO_TOK_KW_WHILE:
        return "KW_WHILE";
    case VELO_TOK_KW_BREAK:
        return "KW_BREAK";
    case VELO_TOK_KW_CONTINUE:
        return "KW_CONTINUE";
    case VELO_TOK_KW_PASS:
        return "KW_PASS";
    case VELO_TOK_KW_SPAWN:
        return "KW_SPAWN";
    case VELO_TOK_KW_INSIDE:
        return "KW_INSIDE";
    case VELO_TOK_KW_WITH:
        return "KW_WITH";
    case VELO_TOK_KW_AS:
        return "KW_AS";
    case VELO_TOK_KW_LAMBDA:
        return "KW_LAMBDA";
    case VELO_TOK_KW_SELECT:
        return "KW_SELECT";
    case VELO_TOK_KW_CASE:
        return "KW_CASE";
    case VELO_TOK_KW_MATCH:
        return "KW_MATCH";
    case VELO_TOK_KW_TIMEOUT:
        return "KW_TIMEOUT";
    case VELO_TOK_KW_IMPORT:
        return "KW_IMPORT";
    case VELO_TOK_KW_TRUE:
        return "KW_TRUE";
    case VELO_TOK_KW_FALSE:
        return "KW_FALSE";
    case VELO_TOK_KW_TRUE_OLD:
        return "KW_TRUE_OLD";
    case VELO_TOK_KW_FALSE_OLD:
        return "KW_FALSE_OLD";
    case VELO_TOK_KW_NONE:
        return "KW_NONE";
    case VELO_TOK_KW_AND:
        return "KW_AND";
    case VELO_TOK_KW_OR:
        return "KW_OR";
    case VELO_TOK_KW_NOT:
        return "KW_NOT";
    case VELO_TOK_KW_AWAIT:
        return "KW_AWAIT";
    case VELO_TOK_KW_TRY:
        return "KW_TRY";
    case VELO_TOK_KW_EXCEPT:
        return "KW_EXCEPT";
    case VELO_TOK_KW_FINALLY:
        return "KW_FINALLY";
    case VELO_TOK_KW_RAISE:
        return "KW_RAISE";
    case VELO_TOK_KW_FROM:
        return "KW_FROM";
    case VELO_TOK_KW_ENUM:
        return "KW_ENUM";
    case VELO_TOK_KW_TYPE:
        return "KW_TYPE";
    case VELO_TOK_KW_YIELD:
        return "KW_YIELD";
    case VELO_TOK_KW_YIELDS:
        return "KW_YIELDS";
    case VELO_TOK_KW_CONST:
        return "KW_CONST";
    case VELO_TOK_KW_ERROR:
        return "KW_ERROR";
    case VELO_TOK_KW_FAIL:
        return "KW_FAIL";
    case VELO_TOK_KW_DEFER:
        return "KW_DEFER";
    case VELO_TOK_KW_ERRDEFER:
        return "KW_ERRDEFER";
    case VELO_TOK_KW_DEL:
        return "KW_DEL";
    case VELO_TOK_PLUS:
        return "PLUS";
    case VELO_TOK_MINUS:
        return "MINUS";
    case VELO_TOK_STAR:
        return "STAR";
    case VELO_TOK_STARSTAR:
        return "STARSTAR";
    case VELO_TOK_SLASH:
        return "SLASH";
    case VELO_TOK_SLASHSLASH:
        return "SLASHSLASH";
    case VELO_TOK_PERCENT:
        return "PERCENT";
    case VELO_TOK_AMP:
        return "AMP";
    case VELO_TOK_PIPE:
        return "PIPE";
    case VELO_TOK_CARET:
        return "CARET";
    case VELO_TOK_TILDE:
        return "TILDE";
    case VELO_TOK_SHL:
        return "SHL";
    case VELO_TOK_SHR:
        return "SHR";
    case VELO_TOK_ASSIGN:
        return "ASSIGN";
    case VELO_TOK_EQ:
        return "EQ";
    case VELO_TOK_NE:
        return "NE";
    case VELO_TOK_LT:
        return "LT";
    case VELO_TOK_LE:
        return "LE";
    case VELO_TOK_GT:
        return "GT";
    case VELO_TOK_GE:
        return "GE";
    case VELO_TOK_PLUSEQ:
        return "PLUSEQ";
    case VELO_TOK_MINUSEQ:
        return "MINUSEQ";
    case VELO_TOK_STAREQ:
        return "STAREQ";
    case VELO_TOK_SLASHEQ:
        return "SLASHEQ";
    case VELO_TOK_SLASHSLASHEQ:
        return "SLASHSLASHEQ";
    case VELO_TOK_PERCENTEQ:
        return "PERCENTEQ";
    case VELO_TOK_STARSTAREQ:
        return "STARSTAREQ";
    case VELO_TOK_PIPEEQ:
        return "PIPEEQ";
    case VELO_TOK_AMPEQ:
        return "AMPEQ";
    case VELO_TOK_CARETEQ:
        return "CARETEQ";
    case VELO_TOK_SHLEQ:
        return "SHLEQ";
    case VELO_TOK_SHREQ:
        return "SHREQ";
    case VELO_TOK_ARROW:
        return "ARROW";
    case VELO_TOK_BANG:
        return "BANG";
    case VELO_TOK_LPAREN:
        return "LPAREN";
    case VELO_TOK_RPAREN:
        return "RPAREN";
    case VELO_TOK_LBRACKET:
        return "LBRACKET";
    case VELO_TOK_RBRACKET:
        return "RBRACKET";
    case VELO_TOK_LBRACE:
        return "LBRACE";
    case VELO_TOK_RBRACE:
        return "RBRACE";
    case VELO_TOK_COLON:
        return "COLON";
    case VELO_TOK_COMMA:
        return "COMMA";
    case VELO_TOK_DOT:
        return "DOT";
    case VELO_TOK_AT:
        return "AT";
    case VELO_TOK_ERROR:
        return "ERROR";
    case VELO_TOK_KIND_COUNT:
    default:
        return "?";
    }
}

bool
velo_token_is_bool_bitop(velo_token_kind_t kind)
{
    return kind == VELO_TOK_AMP || kind == VELO_TOK_PIPE ||
           kind == VELO_TOK_CARET;
}

velo_token_kind_t
velo_token_augassign_binop(velo_token_kind_t kind)
{
    switch (kind) {
    case VELO_TOK_PLUSEQ:
        return VELO_TOK_PLUS;
    case VELO_TOK_MINUSEQ:
        return VELO_TOK_MINUS;
    case VELO_TOK_STAREQ:
        return VELO_TOK_STAR;
    case VELO_TOK_SLASHEQ:
        return VELO_TOK_SLASH;
    case VELO_TOK_SLASHSLASHEQ:
        return VELO_TOK_SLASHSLASH;
    case VELO_TOK_PERCENTEQ:
        return VELO_TOK_PERCENT;
    case VELO_TOK_STARSTAREQ:
        return VELO_TOK_STARSTAR;
    case VELO_TOK_PIPEEQ:
        return VELO_TOK_PIPE;
    case VELO_TOK_AMPEQ:
        return VELO_TOK_AMP;
    case VELO_TOK_CARETEQ:
        return VELO_TOK_CARET;
    case VELO_TOK_SHLEQ:
        return VELO_TOK_SHL;
    case VELO_TOK_SHREQ:
        return VELO_TOK_SHR;
    default:
        return VELO_TOK_EOF;
    }
}

bool
velo_token_is_augassign(velo_token_kind_t kind)
{
    return velo_token_augassign_binop(kind) != VELO_TOK_EOF;
}
