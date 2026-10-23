#ifndef INTERPRETER_H
#define INTERPRETER_H

#include "ast.h"
#include "object.h"
#include "environment.h"

typedef struct Interpreter {
    Environment* env;
    int had_error;
} Interpreter;

Interpreter* interpreter_new(void);
void interpreter_free(Interpreter* interp);
Object* interpreter_eval(Interpreter* interp, ASTNode* node);
Object* interpreter_run(Interpreter* interp, const char* source);
/* The interpreter currently executing Mozhi code (set by interpreter_run).
 * Used by native modules to invoke callbacks; access must hold mz_runtime_lock. */
Interpreter* interpreter_current(void);

#endif
