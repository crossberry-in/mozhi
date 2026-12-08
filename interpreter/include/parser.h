#ifndef PARSER_H
#define PARSER_H

#ifdef __cplusplus
extern "C" {
#endif

#include "token.h"
#include "lexer.h"
#include "ast.h"
#include "mz_diag.h"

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

typedef struct Parser Parser;

typedef ASTNode* (*PrefixParseFn)(Parser* parser);
typedef ASTNode* (*InfixParseFn)(Parser* parser, ASTNode* left);

typedef struct {
    PrefixParseFn prefix;
    InfixParseFn infix;
    Precedence precedence;
} ParseRule;

typedef struct {
    int line, col;
    char ch;
} MZOpenDelim;

#define MZ_MAX_OPEN_DELIMS 64

struct Parser {
    Lexer* lexer;
    Token* cur_token;
    Token* peek_token;
    char** errors;
    int error_count;
    ParseRule rules[256];
    /* central diagnostics sink (not owned); NULL = legacy strings only */
    MZDiagnostics* diag;
    /* stack of currently-open ( [ { for precise "unbalanced" messages */
    MZOpenDelim open[MZ_MAX_OPEN_DELIMS];
    int open_count;
};

Parser* parser_new(Lexer* lexer);
void parser_free(Parser* parser);
void parser_set_diagnostics(Parser* parser, MZDiagnostics* diag);
Program* parser_parse_program(Parser* parser);
void parser_errors_print(Parser* parser);

#ifdef __cplusplus
}
#endif

#endif
