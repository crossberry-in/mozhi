#define _POSIX_C_SOURCE 200809L
#include "token.h"
#include "environment.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

Token* token_create(MZTokenType type, const char* literal, int line, int column) {
    Token* token = static_cast<Token*>(malloc(sizeof(Token)));
    token->type = type;
    if (!literal) {
        token->literal = NULL;
        token->interned = 0;
    } else if (type == TOKEN_IDENT) {
        /* Identifiers are interned process-wide: every env entry name and
         * every identifier token literal shares one canonical pointer, so
         * scope lookups can compare pointers before falling back to strcmp.
         * The intern table lives for the whole process; token_free must not
         * release these. */
        token->literal = const_cast<char*>(mz_intern(literal));
        token->interned = 1;
    } else {
        token->literal = strdup(literal);
        token->interned = 0;
    }
    token->line = line;
    token->column = column;
    return token;
}

void token_free(Token* token) {
    if (token) {
        if (token->literal && !token->interned) free(token->literal);
        free(token);
    }
}

const char* token_type_name(MZTokenType type) {
    switch (type) {
        case TOKEN_EOF: return "EOF";
        case TOKEN_ILLEGAL: return "ILLEGAL";
        case TOKEN_IDENT: return "IDENT";
        case TOKEN_INT: return "INT";
        case TOKEN_FLOAT: return "FLOAT";
        case TOKEN_STRING: return "STRING";
        case TOKEN_INTERPOLATED: return "INTERPOLATED";
        case TOKEN_ASSIGN: return "=";
        case TOKEN_PLUS_ASSIGN: return "+=";
        case TOKEN_MINUS_ASSIGN: return "-=";
        case TOKEN_ASTERISK_ASSIGN: return "*=";
        case TOKEN_SLASH_ASSIGN: return "/=";
        case TOKEN_MODULO_ASSIGN: return "%=";
        case TOKEN_PLUS: return "+";
        case TOKEN_MINUS: return "-";
        case TOKEN_BANG: return "!";
        case TOKEN_ASTERISK: return "*";
        case TOKEN_SLASH: return "/";
        case TOKEN_MODULO: return "%";
        case TOKEN_POWER: return "**";
        case TOKEN_ELLIPSIS: return "...";
        case TOKEN_LT: return "<";
        case TOKEN_GT: return ">";
        case TOKEN_LTE: return "<=";
        case TOKEN_GTE: return ">=";
        case TOKEN_EQ: return "==";
        case TOKEN_NEQ: return "!=";
        case TOKEN_AND: return "and";
        case TOKEN_OR: return "or";
        case TOKEN_COMMA: return ",";
        case TOKEN_SEMICOLON: return ";";
        case TOKEN_COLON: return ":";
        case TOKEN_COLON_COLON: return "::";
        case TOKEN_DOT: return ".";
        case TOKEN_QUERY_DOT: return "?.";
        case TOKEN_QUERY_QUERY: return "??";
        case TOKEN_ARROW: return "->";
        case TOKEN_FATARROW: return "=>";
        case TOKEN_LPAREN: return "(";
        case TOKEN_RPAREN: return ")";
        case TOKEN_LBRACE: return "{";
        case TOKEN_RBRACE: return "}";
        case TOKEN_LBRACKET: return "[";
        case TOKEN_RBRACKET: return "]";
        case TOKEN_CONST: return "const";
        case TOKEN_FN: return "fn";
        case TOKEN_IF: return "if";
        case TOKEN_ELSE: return "else";
        case TOKEN_MATCH: return "match";
        case TOKEN_WHILE: return "while";
        case TOKEN_FOR: return "for";
        case TOKEN_IN: return "in";
        case TOKEN_BREAK: return "break";
        case TOKEN_CONTINUE: return "continue";
        case TOKEN_RETURN: return "return";
        case TOKEN_IMPORT: return "import";
        case TOKEN_PUBLIC: return "public";
        case TOKEN_PRIVATE: return "private";
        case TOKEN_STRUCT: return "struct";
        case TOKEN_ENUM: return "enum";
        case TOKEN_TRAIT: return "trait";
        case TOKEN_IMPL: return "impl";
        case TOKEN_ASYNC: return "async";
        case TOKEN_AWAIT: return "await";
        case TOKEN_TRY: return "try";
        case TOKEN_CATCH: return "catch";
        case TOKEN_THROW: return "throw";
        case TOKEN_DEFER: return "defer";
        case TOKEN_TRUE: return "true";
        case TOKEN_FALSE: return "false";
        case TOKEN_NULL: return "null";
        default: return "UNKNOWN";
    }
}
