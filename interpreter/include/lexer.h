#ifndef LEXER_H
#define LEXER_H

#include "token.h"

typedef struct {
    const char* source;
    int length;
    int position;
    int read_position;
    int line;
    int column;
    char ch;
} Lexer;

Lexer* lexer_new(const char* source);
void lexer_free(Lexer* lexer);
Token* lexer_next_token(Lexer* lexer);

#endif
