#ifndef LEXER_H
#define LEXER_H

#ifdef __cplusplus
extern "C" {
#endif

#include "token.h"
#include "mz_diag.h"

typedef struct {
    const char* source;
    int length;
    int position;
    int read_position;
    int line;
    int column;
    char ch;
    /* optional diagnostics sink (not owned); NULL = legacy silent behavior */
    MZDiagnostics* diag;
} Lexer;

Lexer* lexer_new(const char* source);
void lexer_free(Lexer* lexer);
void lexer_set_diagnostics(Lexer* lexer, MZDiagnostics* diag);
Token* lexer_next_token(Lexer* lexer);

#ifdef __cplusplus
}
#endif

#endif
