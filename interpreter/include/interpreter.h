#ifndef INTERPRETER_H
#define INTERPRETER_H

#include "ast.h"
#include "object.h"
#include "environment.h"

typedef struct {
    Environment* env;
    int had_error;
} Interpreter;

Interpreter* interpreter_new(void);
void interpreter_free(Interpreter* interp);
Object* interpreter_eval(Interpreter* interp, ASTNode* node);
Object* interpreter_run(Interpreter* interp, const char* source);

#endif
