#ifndef INTERPRETER_H
#define INTERPRETER_H

#ifdef __cplusplus
extern "C" {
#endif

#include "ast.h"
#include "object.h"
#include "environment.h"
#include "mz_diag.h"

typedef struct Interpreter {
    Environment* env;
    int had_error;
    /* central diagnostics sink (not owned); NULL = legacy behavior */
    MZDiagnostics* diag;
    /* execution fuel (Error Intelligence Engine): counts evaluated
     * statements + expressions; <0 = unlimited (default). When the
     * limit is hit the run stops with a RT002 diagnostic. */
    long long fuel_limit;
    long long fuel_used;
} Interpreter;

Interpreter* interpreter_new(void);
void interpreter_free(Interpreter* interp);
void interpreter_set_diagnostics(Interpreter* interp, MZDiagnostics* diag);
/* Set the execution fuel limit (RT002). limit < 0 = unlimited. */
void interpreter_set_fuel(Interpreter* interp, long long limit);
Object* interpreter_eval(Interpreter* interp, ASTNode* node);
Object* interpreter_run(Interpreter* interp, const char* source);
/* The interpreter currently executing Mozhi code (set by interpreter_run).
 * Used by native modules to invoke callbacks; access must hold mz_runtime_lock. */
Interpreter* interpreter_current(void);

#ifdef __cplusplus
}
#endif

#endif
