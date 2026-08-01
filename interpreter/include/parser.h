#ifndef PARSER_H
#define PARSER_H

#include "token.h"
#include "lexer.h"
#include "ast.h"

typedef enum {
    PREC_LOWEST,
    PREC_ASSIGN,
    PREC_OR,
    PREC_AND,
    PREC_EQUALITY,
    PREC_COMPARISON,
    PREC_SUM,
    PREC_PRODUCT,
    PREC_POWER,
    PREC_PREFIX,
    PREC_CALL,
    PREC_INDEX,
} Precedence;

typedef ASTNode* (*PrefixParseFn)(void* parser);
typedef ASTNode* (*InfixParseFn)(void* parser, ASTNode* left);

typedef struct {
    PrefixParseFn prefix;
    InfixParseFn infix;
    Precedence precedence;
} ParseRule;

typedef struct {
    Lexer* lexer;
    Token* cur_token;
    Token* peek_token;
    char** errors;
    int error_count;
    ParseRule rules[256];
} Parser;

Parser* parser_new(Lexer* lexer);
void parser_free(Parser* parser);
Program* parser_parse_program(Parser* parser);
void parser_errors_print(Parser* parser);

#endif
