#define _POSIX_C_SOURCE 200809L
#include "interpreter.h"
#include "fast_ops.h"
#include "parser.h"
#include "object.h"
#include "mz_pkg.h"
#include "mzx_module.h"
#include "py_frontend.h"
#include "fast_ops.h"
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <math.h>
#include <ctype.h>
#include <stdlib.h>
#include <time.h>

#ifdef _WIN32
    #include <direct.h>
    #define mkdir(path, mode) _mkdir(path)
#else
    #include <sys/stat.h>
    #include <sys/types.h>
#endif

static Object* eval_program(Interpreter* interp, Program* program);
static Object* eval_statement(Interpreter* interp, ASTNode* node);
static Object* eval_expression(Interpreter* interp, ASTNode* node);
static Object* eval_foreign_import(Interpreter* interp, ImportStatement* imp, ASTNode* node);

/* Currently-running interpreter (for native modules to invoke Mozhi callbacks).
 * The interpreter is not thread-safe: native worker threads must hold the
 * global runtime lock before touching interpreter state. */
static Interpreter* g_current_interp = NULL;
Interpreter* interpreter_current(void) { return g_current_interp; }

/* Reference types share storage (raw env pointers circulate) and must never
 * be freed by intermediate evaluation code. */
static int is_ref_type(ObjectType t) {
    return t == OBJ_ARRAY || t == OBJ_MAP || t == OBJ_NATIVE || t == OBJ_MODULE;
}

/* Safely free an object that might be a shared array reference.
 * Arrays from identifier evaluation are NOT cloned (reference semantics
 * for push/pop mutation), so they must not be freed by intermediate
 * evaluation code. Only env_free should free them. */
static void safe_free(Object* obj) {
    if (!obj) return;
    if (is_ref_type(obj->type)) return;  /* might be shared — don't free */
    object_free(obj);
}

/* ---- Hot-path helpers (v3.13 performance) ----
 *
 * The generic expression evaluator is a recursive switch: every operand
 * read costs a call, a switch dispatch and (for scalars) a pooled shell.
 * The helpers below shortcut the shapes that dominate real loops while
 * ALWAYS falling back to the generic evaluator on any deviation, so the
 * observable semantics — including diagnostics — never change.
 *
 * eval_operand_fast: an IDENTIFIER read (interned-name scope walk, shared
 * reference) or an INT/FLOAT literal (pooled shell) — the two operand
 * kinds that make up almost all arithmetic. NULL means "not one of the
 * fast shapes; use the generic evaluator".
 *
 * loop_guard_eval: the `while IDENT OP IDENT|INT` guard pattern. Both
 * operands are read as BORROWED references (the environment keeps its
 * own; no ref-count traffic, no boolean shell, no infix dispatch) and
 * the comparison runs on raw int64. */
static Object* eval_operand_fast(Interpreter* interp, ASTNode* node) {
    if (!node) return NULL;
    if (node->type == NODE_IDENTIFIER) {
        Object* val = env_get(interp->env, node->token->literal);
        if (!val) return NULL;   /* builtin fallback / NAME001 diagnostics: generic path */
        val->ref_count++;
        return val;
    }
    if (node->type == NODE_INTEGER)
        return object_int_new(((IntegerLiteral*)node)->value);
    if (node->type == NODE_FLOAT)
        return object_float_new(((FloatLiteral*)node)->value);
    return NULL;
}

static int loop_guard_eval(Interpreter* interp, ASTNode* cond, int* out) {
    if (!cond || cond->type != NODE_INFIX) return 0;
    MZTokenType op = cond->token->type;
    if (op != TOKEN_LT && op != TOKEN_LTE && op != TOKEN_GT &&
        op != TOKEN_GTE && op != TOKEN_EQ && op != TOKEN_NEQ) return 0;
    ASTNode* l = ((InfixExpression*)cond)->left;
    ASTNode* r = ((InfixExpression*)cond)->right;
    if (l->type != NODE_IDENTIFIER) return 0;
    if (r->type != NODE_IDENTIFIER && r->type != NODE_INTEGER) return 0;
    Object* lo = env_get(interp->env, l->token->literal);
    if (!lo || lo->type != OBJ_INT) return 0;
    long long a = lo->as.int_val;
    long long b;
    if (r->type == NODE_INTEGER) {
        b = ((IntegerLiteral*)r)->value;
    } else {
        Object* ro = env_get(interp->env, r->token->literal);
        if (!ro || ro->type != OBJ_INT) return 0;
        b = ro->as.int_val;
    }
    switch (op) {
        case TOKEN_LT:  *out = fast_int_lt(a, b); break;
        case TOKEN_LTE: *out = fast_int_le(a, b); break;
        case TOKEN_GT:  *out = fast_int_gt(a, b); break;
        case TOKEN_GTE: *out = fast_int_ge(a, b); break;
        case TOKEN_EQ:  *out = fast_int_eq(a, b); break;
        case TOKEN_NEQ: *out = fast_int_ne(a, b); break;
        default: return 0;
    }
    return 1;
}

Interpreter* interpreter_new(void) {
    Interpreter* interp = static_cast<Interpreter*>(malloc(sizeof(Interpreter)));
    interp->env = env_new(NULL);
    interp->had_error = 0;
    interp->diag = NULL;
    interp->fuel_limit = -1; /* unlimited unless configured */
    interp->fuel_used = 0;
    return interp;
}

void interpreter_set_fuel(Interpreter* interp, long long limit) {
    if (interp) { interp->fuel_limit = limit; interp->fuel_used = 0; }
}

void interpreter_set_diagnostics(Interpreter* interp, MZDiagnostics* diag) {
    if (interp) interp->diag = diag;
}

/* Evaluate a parsed node inside an existing interpreter. Returns a newly
 * owned Object. */
Object* interpreter_eval(Interpreter* interp, ASTNode* node) {
    Interpreter* saved = g_current_interp;
    g_current_interp = interp;
    Object* result = eval_statement(interp, node);
    g_current_interp = saved;
    return result;
}

/* Create a runtime error object AND record a structured diagnostic.
 * The returned Object carries the exact same message text as before
 * (compatibility); the diagnostic adds code/span/help metadata.
 * `node` may be NULL for errors without a source position. */
static Object* rt_error(Interpreter* interp, ASTNode* node,
                        const char* code, const char* fmt, ...) {
    char msg[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    if (interp->diag) {
        int line = 0, col = 0, el = 0, ec = 0;
        if (node && node->token) {
            line = node->token->line;
            col = node->token->column;
            el = line;
            int len = node->token->literal ? (int)strlen(node->token->literal) : 0;
            ec = len > 0 ? col + len - 1 : col;
        }
        mz_diag_emit_code(interp->diag, code, line, col, el, ec, "%s", msg);
    }
    return object_error_new(msg);
}

/* Execution fuel (RT002): one unit per evaluated statement/expression.
 * Unlimited by default; enabled with --fuel N or MOZHI_FUEL. Returns a
 * fuel-exhausted error object when the limit is hit, NULL otherwise. */
static Object* fuel_check(Interpreter* interp, ASTNode* node) {
    if (interp->fuel_limit < 0) return NULL;
    interp->fuel_used++;
    if (interp->fuel_used <= interp->fuel_limit) return NULL;
    if (interp->diag && interp->diag->count < 200) {
        int line = 0, col = 0;
        if (node && node->token) { line = node->token->line; col = node->token->column; }
        mz_diag_emit_code(interp->diag, "RT002", line, col, line, col,
                          "execution exceeded the configured fuel limit of %lld steps",
                          interp->fuel_limit);
        {
            char helpbuf[256];
            snprintf(helpbuf, sizeof(helpbuf),
                     "increase the fuel limit: mozhi run <file> --fuel 1000000000 "
                     "(or set MOZHI_FUEL); current limit: %lld",
                     interp->fuel_limit);
            mz_diag_set_help(interp->diag, "%s", helpbuf);
        }
    }
    return object_error_new("Execution fuel exhausted");
}

void interpreter_free(Interpreter* interp) {
    env_free(interp->env);
    free(interp);
}

Object* interpreter_run(Interpreter* interp, const char* source) {
    Interpreter* saved = g_current_interp;
    g_current_interp = interp;
    Lexer* lexer = lexer_new(source);
    Parser* parser = parser_new(lexer);
    /* Wire the central diagnostics engine (if attached) into lexing and
     * parsing so code/spans are recorded while the source is available. */
    if (interp->diag) {
        mz_diag_set_source(interp->diag, source, interp->diag->file);
        lexer_set_diagnostics(lexer, interp->diag);
        parser_set_diagnostics(parser, interp->diag);
    }
    Program* program = parser_parse_program(parser);
    
    if (parser->error_count > 0) {
        /* Diagnostics (codes, spans, carets) are rendered by the CLI from
         * the engine; only print legacy strings when no engine is attached. */
        if (!interp->diag) parser_errors_print(parser);
        interp->had_error = 1;
        parser_free(parser);
        lexer_free(lexer);
        g_current_interp = saved;
        return object_error_new("Parse errors");
    }
    
    Object* result = eval_program(interp, program);
    
    ast_node_free((ASTNode*)program);
    parser_free(parser);
    lexer_free(lexer);
    
    g_current_interp = saved;
    return result;
}

static Object* eval_block(Interpreter* interp, BlockStatement* block);

static Object* eval_program(Interpreter* interp, Program* program) {
    ASTNode* stmt = program->statements;
    Object* result = object_null_new();

    while (stmt) {
        safe_free(result);
        result = eval_statement(interp, stmt);
        if (result->type == OBJ_RETURN || result->type == OBJ_ERROR) {
            return result;
        }
        stmt = stmt->next;
    }

    return result;
}

static Object* eval_block(Interpreter* interp, BlockStatement* block) {
    ASTNode* stmt = block->statements;
    Object* result = object_null_new();
    
    while (stmt) {
        safe_free(result);
        result = eval_statement(interp, stmt);
        if (result->type == OBJ_RETURN || result->type == OBJ_ERROR || 
            result->type == OBJ_BREAK || result->type == OBJ_CONTINUE) {
            return result;
        }
        stmt = stmt->next;
    }
    return result;
}


/* Foreign-language import: `import python "mod.py" as alias`.
 *
 * The imported source is converted IN-PROCESS by the matching language
 * frontend (a real parser — no subprocess, no network, no execution of the
 * original source). The converted Mozhi text is parsed and evaluated in a
 * child environment bound as an OBJ_MODULE under the alias, so
 * `alias.function(...)` access works like any other namespace import.
 *
 * Path safety: the path must be relative, contain no '..' component, no
 * backslashes, and resolve to a readable file within the size limit.
 * Conversion failures surface as positioned PYFR### diagnostics pointing
 * into the ORIGINAL source. */
static Object* eval_foreign_import(Interpreter* interp, ImportStatement* imp,
                                   ASTNode* node) {
    const char* lang = imp->import_lang;
    const char* path = imp->import_path;
    const char* alias = imp->import_alias;
    int line = node->token ? node->token->line : 0;
    int col = node->token ? node->token->column : 0;

    if (!mz_frontend_available(lang)) {
        const char* v = mz_frontend_version(lang);
        char err[512];
        snprintf(err, sizeof(err),
                 "language frontend '%s' is not implemented in this build "
                 "(implemented: python v%s)", lang, v ? v : "none");
        if (interp->diag) {
            mz_diag_emit_code(interp->diag, "MZFR001", line, col, line, col + 1,
                              "language frontend '%s' is not implemented", lang);
            mz_diag_set_help(interp->diag,
                             "see docs/UNIVERSAL_IMPORT.md for the supported "
                             "languages and the import roadmap");
        }
        return object_error_new(err);
    }

    /* path validation */
    if (!path || !path[0]) {
        if (interp->diag) {
            mz_diag_emit_code(interp->diag, "IMPORT004", line, col, line, col + 1,
                              "empty import path");
        }
        return object_error_new("language import has an empty path");
    }
    if (path[0] == '/' || strchr(path, '\\') || strstr(path, "..")) {
        if (interp->diag) {
            mz_diag_emit_code(interp->diag, "IMPORT004", line, col, line, col + 1,
                              "import path '%s' must be relative to the script "
                              "and must not contain '..', backslashes or absolute segments",
                              path);
            mz_diag_set_help(interp->diag,
                             "keep imported sources inside the project directory "
                             "(path traversal is rejected for safety)");
        }
        char err[600];
        snprintf(err, sizeof(err),
                 "unsafe import path '%s' (relative project paths only)", path);
        return object_error_new(err);
    }

    /* resolve against the script directory (published by run_file), then CWD */
    char filepath[1024] = {0};
    const char* ctx_dir = mz_pkg_current_dir();
    FILE* f = NULL;
    if (ctx_dir && ctx_dir[0]) {
        snprintf(filepath, sizeof(filepath), "%s/%s", ctx_dir, path);
        f = fopen(filepath, "rb");
    }
    if (!f) {
        snprintf(filepath, sizeof(filepath), "%s", path);
        f = fopen(filepath, "rb");
    }
    if (!f) {
        char err[700];
        snprintf(err, sizeof(err), "Cannot import '%s': file '%s' not found",
                 alias, path);
        if (interp->diag) {
            mz_diag_emit_code(interp->diag, "IMPORT001", line, col, line, col + 1,
                              "file '%s' not found", path);
            mz_diag_set_help(interp->diag,
                             "put '%s' next to your script (language imports "
                             "resolve relative to the script directory)", path);
        }
        return object_error_new(err);
    }
    fseek(f, 0, SEEK_END);
    long fsize = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (fsize < 0 || fsize > (long)PY_MAX_SOURCE_BYTES) {
        fclose(f);
        if (interp->diag) {
            mz_diag_emit_code(interp->diag, "PYFR003", line, col, line, col + 1,
                              "imported source exceeds the size limit (%d bytes)",
                              PY_MAX_SOURCE_BYTES);
        }
        char err[512];
        snprintf(err, sizeof(err), "import '%s' exceeds the size limit", path);
        return object_error_new(err);
    }
    char* src = static_cast<char*>(malloc((size_t)fsize + 1));
    if (!src) { fclose(f); return object_error_new("out of memory"); }
    size_t rd = fread(src, 1, (size_t)fsize, f);
    fclose(f);
    src[rd] = 0;

    /* convert (never execute) */
    PyDiagList diags;
    char* converted = mz_frontend_convert(lang, src, rd, &diags);
    free(src);
    if (!converted) {
        if (interp->diag) {
            for (int i = 0; i < diags.count; i++) {
                mz_diag_emit_code(interp->diag, diags.items[i].code,
                                  diags.items[i].line, diags.items[i].col,
                                  diags.items[i].line, diags.items[i].col + 1,
                                  "%s", diags.items[i].message);
            }
            mz_diag_set_help(interp->diag,
                             "conversion failed in '%s' — positions refer to the "
                             "python source; see docs/UNIVERSAL_IMPORT.md for the "
                             "supported subset", path);
        }
        char err[600];
        snprintf(err, sizeof(err),
                 "import '%s': %s conversion failed with %d diagnostic(s)",
                 path, lang, diags.total);
        return object_error_new(err);
    }

    /* the converted text must parse cleanly — it is validated here before
     * anything executes */
    Lexer* lex = lexer_new(converted);
    Parser* parser = parser_new(lex);
    Program* prog = parser_parse_program(parser);
    free(converted);
    Object* result = NULL;
    if (parser->error_count != 0) {
        result = object_error_new("internal error: converted module text failed "
                                  "to parse (please report this)");
    } else {
        /* evaluate in a child environment, bind as OBJ_MODULE */
        Environment* module_env = env_new(interp->env);
        Environment* saved_env = interp->env;
        interp->env = module_env;
        ASTNode* stmt = prog->statements;
        while (stmt) {
            Object* r = eval_statement(interp, stmt);
            if (r && r->type == OBJ_ERROR) {
                result = r;
                break;
            }
            if (r) object_free(r);
            stmt = stmt->next;
        }
        interp->env = saved_env;
        if (!result) {
            Object* mod_obj = object_module_new(alias, module_env);
            env_set(interp->env, alias, mod_obj);
        } else {
            env_free(module_env);
        }
    }
    parser_free(parser);
    lexer_free(lex);
    return result ? result : object_null_new();
}

/* ------------------------------------------------------------------ */
/* Package export visibility helpers                                   */
/* ------------------------------------------------------------------ */

/* Collect the top-level `pub fn` names of a parsed module program.
 * Returns a malloc'd array of malloc'd strings (NULL when the module
 * declares no public functions — callers then keep legacy visibility). */
static char** collect_public_fns(Program* prog, int* out_count) {
    *out_count = 0;
    if (!prog || !prog->statements) return NULL;
    char** names = NULL;
    int count = 0, cap = 0;
    for (ASTNode* s = prog->statements; s; s = s->next) {
        if (s->type != NODE_FUNC) continue;
        FuncDeclaration* fd = (FuncDeclaration*)s;
        if (!fd->is_public || !fd->name) continue;
        if (count == cap) {
            cap = cap ? cap * 2 : 8;
            char** grown = static_cast<char**>(realloc(names, sizeof(char*) * cap));
            if (!grown) break;
            names = grown;
        }
        names[count++] = strdup(fd->name);
    }
    *out_count = count;
    if (count > 0) return names;
    free(names);
    *out_count = 0;
    return NULL;
}

/* Read a module source file (size-capped). malloc'd text or NULL. */
static char* read_module_source(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 0 || size > (4L * 1024 * 1024)) { fclose(f); return NULL; }
    char* source = static_cast<char*>(malloc((size_t)size + 1));
    if (!source) { fclose(f); return NULL; }
    size_t rd = fread(source, 1, (size_t)size, f);
    fclose(f);
    source[rd] = 0;
    return source;
}

/* Evaluate a parsed module program in a child environment and bind the
 * selected symbols into the importer's scope. Shared by the selective
 * import path. When the module used `pub fn` anywhere, only public
 * functions may be bound (PKG011); unknown symbols are PKG010. */
static Object* bind_selected_symbols(Interpreter* interp, ImportStatement* imp,
                                     const char* shown_name,
                                     Program* prog, Environment* module_env,
                                     int line, int col) {
    /* did the module use pub anywhere? */
    int pub_count = 0;
    char** pub_names = collect_public_fns(prog, &pub_count);

    for (int i = 0; i < imp->select_count; i++) {
        const char* sym = imp->select_names[i];
        Object* val = env_get(module_env, sym);
        if (!val) {
            if (interp->diag) {
                mz_diag_emit_code(interp->diag, "PKG010", line, col, line, col + 1,
                                  "exported symbol '%s' not found in package '%s'",
                                  sym, shown_name);
                mz_diag_set_help(interp->diag,
                                 "run 'mz pkg inspect %s' to list the exported "
                                 "symbols of an installed package", shown_name);
            }
            char err[512];
            snprintf(err, sizeof(err),
                     "Cannot import '%s' from '%s': exported symbol not found",
                     sym, shown_name);
            if (pub_names) {
                for (int j = 0; j < pub_count; j++) free(pub_names[j]);
                free(pub_names);
            }
            return object_error_new(err);
        }
        /* strict_pub decision: module used pub and the symbol is a
         * function that is not in the export list */
        int is_fn = (val->type == OBJ_FUNCTION);
        int denied = 0;
        if (is_fn && pub_names) {
            denied = 1;
            for (int j = 0; j < pub_count; j++) {
                if (strcmp(pub_names[j], sym) == 0) { denied = 0; break; }
            }
        }
        if (denied) {
            if (interp->diag) {
                mz_diag_emit_code(interp->diag, "PKG011", line, col, line, col + 1,
                                  "function '%s' is private to module '%s'",
                                  sym, shown_name);
                mz_diag_set_help(interp->diag,
                                 "declare it as 'pub fn %s' in the package "
                                 "source to export it across the package boundary",
                                 sym);
            }
            char err[512];
            snprintf(err, sizeof(err),
                     "Cannot import '%s' from '%s': private symbol access",
                     sym, shown_name);
            if (pub_names) {
                for (int j = 0; j < pub_count; j++) free(pub_names[j]);
                free(pub_names);
            }
            return object_error_new(err);
        }
        env_set(interp->env, sym, object_clone(val));
    }

    if (pub_names) {
        for (int j = 0; j < pub_count; j++) free(pub_names[j]);
        free(pub_names);
    }
    return NULL;
}

/* Selective import: `from <pkg> import name1, name2`.
 *
 * Resolution order (spec): project-local modules, project-local
 * dependencies, installed packages, then native stdlib members.
 * The module itself is evaluated in a child environment (its side
 * effects run once), then only the selected symbols are bound into
 * the importer's scope. */
static Object* eval_selective_import(Interpreter* interp, ImportStatement* imp,
                                     ASTNode* node) {
    const char* mod_name = imp->module_name;
    int line = node->token ? node->token->line : 0;
    int col = node->token ? node->token->column : 0;

    /* 1. Project-local module files (spec priority: project modules and
     *    dependencies first). */
    char filepath[1024] = {0};
    char found_root[1024] = {0};
    int is_package = 0;
    static const char* local_probes[] = { "./%s.mz", "./src/%s.mz", NULL };
    for (int i = 0; local_probes[i]; i++) {
        char p[600];
        snprintf(p, sizeof(p), local_probes[i], mod_name);
        FILE* tf = fopen(p, "rb");
        if (tf) { fclose(tf); snprintf(filepath, sizeof(filepath), "%s", p); break; }
    }

    /* 2. Installed packages (project-local and global package roots). */
    MzPkgInfo pkg_info;
    memset(&pkg_info, 0, sizeof(pkg_info));
    if (!filepath[0] && mz_pkg_resolve(mod_name, &pkg_info)) {
        snprintf(filepath, sizeof(filepath), "%s/%s", pkg_info.root, pkg_info.entry);
        snprintf(found_root, sizeof(found_root), "%s", pkg_info.root);
        is_package = 1;
    }

    /* 2b. Installed binary module: an MZX library container entry.
     * Selected symbols are bound from the export table; the module is
     * initialized once per process (duplicate imports share it). */
    if (filepath[0] && is_package && mzx_is_container_path(filepath)) {
        Object* mod = mzx_module_load(filepath);
        if (mod && mod->type == OBJ_ERROR) return mod;
        if (!mod) {
            return object_error_new("binary module import failed");
        }
        for (int i = 0; i < imp->select_count; i++) {
            const char* sym = imp->select_names[i];
            Object* val = env_get(mod->as.module.env, sym);
            if (!val) {
                if (interp->diag) {
                    mz_diag_emit_code(interp->diag, "PKG010", line, col, line, col + 1,
                                      "exported symbol '%s' not found in module '%s'",
                                      sym, mod_name);
                }
                char err[512];
                snprintf(err, sizeof(err),
                         "Cannot import '%s' from '%s': exported symbol not found",
                         sym, mod_name);
                return object_error_new(err);
            }
            env_set(interp->env, sym, object_clone(val));
        }
        return object_null_new();
    }

    /* 3. Native stdlib members (`from math import sqrt`). */
    if (!filepath[0] && native_module_exists(mod_name)) {
        Object* mod = native_module_create(mod_name);
        for (int i = 0; i < imp->select_count; i++) {
            const char* sym = imp->select_names[i];
            Object* val = env_get(mod->as.module.env, sym);
            if (!val) {
                if (interp->diag) {
                    mz_diag_emit_code(interp->diag, "PKG010", line, col, line, col + 1,
                                      "exported symbol '%s' not found in module '%s'",
                                      sym, mod_name);
                }
                char err[512];
                snprintf(err, sizeof(err),
                         "Cannot import '%s' from '%s': exported symbol not found",
                         sym, mod_name);
                return object_error_new(err);
            }
            env_set(interp->env, sym, object_clone(val));
        }
        return object_null_new();
    }

    if (!filepath[0]) {
        if (interp->diag) {
            mz_diag_emit_code(interp->diag, "PKG003", line, col, line, col + 1,
                              "package '%s' is not installed", mod_name);
            mz_diag_set_help(interp->diag,
                             "install it with: mz install github:<user>/<repo>\n"
                             "  or from a local directory: mz install ./my-package");
        }
        char err[512];
        snprintf(err, sizeof(err),
                 "Cannot import from '%s': package is not installed", mod_name);
        return object_error_new(err);
    }

    char* source = read_module_source(filepath);
    if (!source) {
        char err[600];
        snprintf(err, sizeof(err), "Cannot open '%s' for import", filepath);
        return object_error_new(err);
    }

    Lexer* lex = lexer_new(source);
    Parser* parser = parser_new(lex);
    Program* prog = parser_parse_program(parser);
    free(source);

    Object* result = NULL;
    if (parser->error_count != 0) {
        char err[600];
        snprintf(err, sizeof(err), "Import from '%s': parse error in %s",
                 mod_name, filepath);
        result = object_error_new(err);
    } else {
        Environment* module_env = env_new(interp->env);
        Environment* saved_env = interp->env;
        interp->env = module_env;
        const char* saved_pkg_dir = mz_pkg_current_dir();
        char pkg_dir_save[1024] = {0};
        if (saved_pkg_dir) snprintf(pkg_dir_save, sizeof(pkg_dir_save), "%s", saved_pkg_dir);
        if (is_package) mz_pkg_set_current_dir(found_root);

        ASTNode* stmt = prog->statements;
        while (stmt) {
            Object* r = eval_statement(interp, stmt);
            if (r && r->type == OBJ_ERROR) { result = r; break; }
            if (r) object_free(r);
            stmt = stmt->next;
        }

        interp->env = saved_env;
        if (is_package) mz_pkg_set_current_dir(pkg_dir_save);

        if (!result) {
            result = bind_selected_symbols(interp, imp, mod_name, prog,
                                           module_env, line, col);
        }
        if (result) env_free(module_env);
        /* On success module_env stays alive: the bound function objects
         * capture it as their closure scope. */
    }

    parser_free(parser);
    lexer_free(lex);
    mz_pkg_info_free(&pkg_info);
    return result ? result : object_null_new();
}


static Object* eval_statement(Interpreter* interp, ASTNode* node) {
    if (!node) return object_null_new();
    { Object* fuel_err = fuel_check(interp, node); if (fuel_err) return fuel_err; }
    switch (node->type) {
        case NODE_EXPRESSION:
            return eval_expression(interp, ((ExpressionStatement*)node)->expression);
        
        case NODE_CONST: {
            ConstStatement* con = (ConstStatement*)node;
            Object* value = eval_expression(interp, con->value);
            if (value->type == OBJ_ERROR) return value;
            env_set(interp->env, con->name, value);
            return object_null_new();
        }
        
        case NODE_RETURN: {
            ReturnStatement* ret = (ReturnStatement*)node;
            Object* value = ret->value ? eval_expression(interp, ret->value) : object_null_new();
            if (value->type == OBJ_ERROR) return value;
            return object_return_new(value);
        }
        
        case NODE_BREAK:
            return object_new(OBJ_BREAK);
        
        case NODE_CONTINUE:
            return object_new(OBJ_CONTINUE);
        
        case NODE_FUNC: {
            FuncDeclaration* fn = (FuncDeclaration*)node;
            FunctionLiteral* func_def = (FunctionLiteral*)ast_node_new(NODE_FUNCTION, fn->base.token);
            func_def->parameters = NULL;
            func_def->param_names = fn->param_names;
            func_def->param_count = fn->param_count;
            func_def->param_defaults = fn->param_defaults;
            func_def->rest_param_name = fn->rest_param_name;
            func_def->name = strdup(fn->name);
            func_def->body = fn->body;
            func_def->is_public = fn->is_public;
            Object* func_obj = object_function_new(func_def, interp->env);
            env_set(interp->env, fn->name, func_obj);
            return object_null_new();
        }
        
        case NODE_IMPORT: {
            /* Load and evaluate the imported module */
            ImportStatement* imp = (ImportStatement*)node;

            /* Foreign-language import: convert in-process, never execute
             * the original source (docs/UNIVERSAL_IMPORT.md). */
            if (imp->import_lang) {
                return eval_foreign_import(interp, imp, node);
            }

            const char* mod_name = imp->module_name;

            /* Check for the "alias|package-name" syntax (from "import alias from 'pkg'") */
            const char* pipe = strchr(mod_name, '|');
            char alias[128] = {0};
            char pkg_name[256] = {0};
            int is_namespace_import = 0;
            int is_file_path = 0;  /* true if pkg_name ends with .mz */

            if (pipe) {
                size_t alen = pipe - mod_name;
                if (alen >= sizeof(alias)) alen = sizeof(alias) - 1;
                memcpy(alias, mod_name, alen);
                alias[alen] = 0;
                strncpy(pkg_name, pipe + 1, sizeof(pkg_name) - 1);
                is_namespace_import = 1;
                /* Check if it's a file path (ends with .mz) */
                int plen = strlen(pkg_name);
                if (plen >= 3 && strcmp(pkg_name + plen - 3, ".mz") == 0) {
                    is_file_path = 1;
                }
            }

            /* Selective import: `from math import add, multiply`.
             * Handled by its own evaluator — resolution order, export
             * validation (PKG010) and pub visibility (PKG011) apply. */
            if (imp->select_count > 0) {
                return eval_selective_import(interp, imp, node);
            }

            /* Build search paths:
             * 1. installed packages   (project-local, global, MZ_LIB)
             * 2. native stdlib        (math, json, web, http, fs, db, ...)
             * 3. flat libs/local files and network downloads
             * Installed packages take priority over the standard library:
             * a package named `math` shadows the builtin `math` module. */
            char home_path[512] = {0};
            const char* home = getenv("HOME");
            if (home) {
                snprintf(home_path, sizeof(home_path), "%s/.mozhi/libs", home);
            }

            /* For namespace imports, also derive a "basename" from the package name.
             * e.g. "mozhi-http" → "http", "mozhi-html" → "html" */
            char pkg_base[256] = {0};
            if (is_namespace_import) {
                const char* base = pkg_name;
                if (strncmp(base, "mozhi-", 6) == 0) base += 6;
                strncpy(pkg_base, base, sizeof(pkg_base) - 1);
                /* Convert hyphens to underscores for directory matching */
                for (char* p = pkg_base; *p; p++) if (*p == '-') *p = '_';
            }

            /* Try to find the library file */
            char filepath[1024] = {0};
            int found = 0;

            /* Helper: try to open a path, set found if successful */
            #define TRY_PATH(path) do { \
                FILE* tf = fopen(path, "r"); \
                if (tf) { fclose(tf); strncpy(filepath, path, sizeof(filepath)-1); found = 1; } \
            } while(0)

            /* =========================================================
             * Installed packages (`mz install github:user/repo`, local
             * directories). Package dirs contain a mozhi.toml (or legacy
             * package.toml) manifest and live in:
             *   ./.mozhi/packages/<name>/   (project-local, spec layout)
             *   ./.mozhi/pkg/<name>/        (project-local, legacy)
             *   nx_modules/<name>/          (nxc installs; nearest ancestor)
             *   $MOZHI_PACKAGES/<name>/     (explicit override)
             *   $MZ_LIB/pkg/<name>/         (MZ_LIB override)
             *   $MZ_LIB/<name>/             (custom nxc destination)
             *   ~/.mozhi/packages/<name>/   (global, spec layout)
             *   ~/.mozhi/pkg/<name>/        (global, legacy)
             * Installed packages take priority over the native stdlib and
             * network downloads and load with module (namespace) semantics,
             * so `math.add()` style access works for both `import math`
             * and `import a from "math"`. */
            int is_package = 0;
            MzPkgInfo pkg_info;
            memset(&pkg_info, 0, sizeof(pkg_info));
            if (!is_file_path) {
                const char* want = is_namespace_import ? pkg_name : mod_name;
                if (want[0] && !mz_pkg_resolve(want, &pkg_info)) {
                    /* namespace imports also accept the derived basename
                     * (e.g. "mozhi-http" → "http") */
                    if (is_namespace_import && pkg_base[0]) {
                        mz_pkg_resolve(pkg_base, &pkg_info);
                    }
                }
                if (pkg_info.root) {
                    snprintf(filepath, sizeof(filepath), "%s/%s",
                             pkg_info.root, pkg_info.entry);
                    found = 1;
                    is_package = 1;
                }
            }

            /* Native modules (math, json, web, http, fs, db, template) —
             * only when no installed package claimed the name above. */
            if (!found) {
                if (!is_namespace_import) {
                    if (native_module_exists(mod_name)) {
                        Object* mod = native_module_create(mod_name);
                        env_set(interp->env, mod_name, mod);
                        return object_null_new();
                    }
                } else {
                    const char* native_name = NULL;
                    if (native_module_exists(alias)) native_name = alias;
                    else if (native_module_exists(pkg_name)) native_name = pkg_name;
                    else {
                        const char* base = pkg_name;
                        if (strncmp(base, "mozhi-", 6) == 0) base += 6;
                        if (native_module_exists(base)) native_name = base;
                    }
                    if (native_name) {
                        Object* mod = native_module_create(native_name);
                        env_set(interp->env, alias[0] ? alias : native_name, mod);
                        return object_null_new();
                    }
                }
            }

            if (!found) { /* installed packages take priority over flat libs + network */
            if (is_file_path) {
                /* import alias from "file.mz" — direct file path.
                 * Inside an installed package, resolve relative to the
                 * package root first so multi-file packages work from
                 * any working directory. */
                const char* pkg_ctx = mz_pkg_current_dir();
                if (pkg_ctx && pkg_name[0] && pkg_name[0] != '/') {
                    char p[1024];
                    snprintf(p, sizeof(p), "%s/%s", pkg_ctx, pkg_name);
                    TRY_PATH(p);
                }
                if (!found) TRY_PATH(pkg_name);
                if (!found) { char p[600]; snprintf(p, sizeof(p), "./.mozhi/libs/%s", pkg_name); TRY_PATH(p); }
                if (!found) { char p[600]; snprintf(p, sizeof(p), "./%s", pkg_name); TRY_PATH(p); }
                if (!found && home_path[0]) { char p[600]; snprintf(p, sizeof(p), "%s/%s", home_path, pkg_name); TRY_PATH(p); }
                if (!found) { char p[600]; snprintf(p, sizeof(p), "./src/%s", pkg_name); TRY_PATH(p); }
            } else if (is_namespace_import) {
                /* import alias from "mozhi-http"
                 * Try many patterns in both project-local and global dirs */
                /* 1. ./.mozhi/libs/<alias>.mz  (flat, alias-based) */
                { char p[600]; snprintf(p, sizeof(p), "./.mozhi/libs/%s.mz", alias); TRY_PATH(p); }
                /* 2. ./.mozhi/libs/<alias>/<alias>.mz */
                { char p[600]; snprintf(p, sizeof(p), "./.mozhi/libs/%s/%s.mz", alias, alias); TRY_PATH(p); }
                /* 3. ./.mozhi/libs/<pkg_base>.mz */
                { char p[600]; snprintf(p, sizeof(p), "./.mozhi/libs/%s.mz", pkg_base); TRY_PATH(p); }
                /* 4. ./.mozhi/libs/<pkg_base>/<pkg_base>.mz */
                { char p[600]; snprintf(p, sizeof(p), "./.mozhi/libs/%s/%s.mz", pkg_base, pkg_base); TRY_PATH(p); }
                /* 5. ./.mozhi/libs/<pkg_name>.mz */
                { char p[600]; snprintf(p, sizeof(p), "./.mozhi/libs/%s.mz", pkg_name); TRY_PATH(p); }

                /* 6-10. Same patterns in ~/.mozhi/libs/ */
                if (!found && home_path[0]) {
                    { char p[600]; snprintf(p, sizeof(p), "%s/%s.mz", home_path, alias); TRY_PATH(p); }
                }
                if (!found && home_path[0]) {
                    { char p[600]; snprintf(p, sizeof(p), "%s/%s/%s.mz", home_path, alias, alias); TRY_PATH(p); }
                }
                if (!found && home_path[0]) {
                    { char p[600]; snprintf(p, sizeof(p), "%s/%s.mz", home_path, pkg_base); TRY_PATH(p); }
                }
                if (!found && home_path[0]) {
                    { char p[600]; snprintf(p, sizeof(p), "%s/%s/%s.mz", home_path, pkg_base, pkg_base); TRY_PATH(p); }
                }
                if (!found && home_path[0]) {
                    { char p[600]; snprintf(p, sizeof(p), "%s/%s.mz", home_path, pkg_name); TRY_PATH(p); }
                }

                /* 11. Try registry.json cache lookup in project-local dir */
                if (!found) {
                    FILE* rf = fopen("./.mozhi/cache/registry.json", "r");
                    if (!rf) rf = fopen("./.mozhi/libs/registry.json", "r");
                    if (!rf && home_path[0]) {
                        char rp[600];
                        snprintf(rp, sizeof(rp), "%s/../cache/registry.json", home_path);
                        rf = fopen(rp, "r");
                    }
                    if (rf) {
                        fseek(rf, 0, SEEK_END);
                        long rsz = ftell(rf);
                        fseek(rf, 0, SEEK_SET);
                        char* rsrc = static_cast<char*>(malloc(rsz + 1));
                        fread(rsrc, 1, rsz, rf);
                        rsrc[rsz] = 0;
                        fclose(rf);

                        /* Search for "name": "<pkg_name>" then find "install": "..." */
                        char needle[300];
                        snprintf(needle, sizeof(needle), "\"name\": \"%s\"", pkg_name);
                        char* p = strstr(rsrc, needle);
                        if (p) {
                            char* inst = strstr(p, "\"install\":");
                            if (inst) {
                                char* q1 = strchr(inst + 10, '"');
                                if (q1) {
                                    char* q2 = strchr(q1 + 1, '"');
                                    if (q2) {
                                        size_t ilen = q2 - q1 - 1;
                                        /* Try project-local */
                                        char p2[600];
                                        snprintf(p2, sizeof(p2), "./.mozhi/libs/%.*s", (int)ilen, q1 + 1);
                                        TRY_PATH(p2);
                                        /* Try global */
                                        if (!found && home_path[0]) {
                                            snprintf(p2, sizeof(p2), "%s/%.*s", home_path, (int)ilen, q1 + 1);
                                            TRY_PATH(p2);
                                        }
                                    }
                                }
                            }
                        }
                        free(rsrc);
                    }
                }

                /* 12. Auto-download from GitHub if still not found */
                if (!found) {
                    /* Build the GitHub raw URL based on package name.
                     * Try: https://raw.githubusercontent.com/crossberry-in/mozhi-doc/main/libs/<pkg_base>/<pkg_base>.mz */
                    char url[600];
                    char dest[600];

                    /* Try downloading to ./.mozhi/libs/<alias>.mz */
                    mkdir("./.mozhi", 0755);
                    mkdir("./.mozhi/libs", 0755);

                    snprintf(dest, sizeof(dest), "./.mozhi/libs/%s.mz", alias);
                    snprintf(url, sizeof(url),
                             "https://raw.githubusercontent.com/crossberry-in/mozhi-doc/main/libs/%s/%s.mz",
                             pkg_base, pkg_base);

                    /* Use system() to run curl */
                    char cmd[1200];
                    snprintf(cmd, sizeof(cmd), "curl -fsSL --max-time 10 '%s' -o '%s' 2>/dev/null", url, dest);
                    int ret = system(cmd);
                    if (ret == 0) {
                        FILE* cf = fopen(dest, "r");
                        if (cf) {
                            fseek(cf, 0, SEEK_END);
                            long sz = ftell(cf);
                            fclose(cf);
                            if (sz > 10) {
                                strncpy(filepath, dest, sizeof(filepath) - 1);
                                found = 1;
                            } else {
                                remove(dest);
                            }
                        }
                    }

                    /* If alias-based download failed, try the registry install path */
                    if (!found) {
                        /* Download registry first. Cache-busting query keeps
                         * freshly added packages visible through the CDN
                         * (metadata freshness only — never a bypass of
                         * package integrity checks). */
                        char reg_dest[600];
                        snprintf(reg_dest, sizeof(reg_dest), "./.mozhi/cache/registry.json");
                        mkdir("./.mozhi/cache", 0755);
                        snprintf(cmd, sizeof(cmd),
                                 "curl -fsSL --max-time 10 -H 'Cache-Control: no-cache' "
                                 "'https://raw.githubusercontent.com/crossberry-in/mozhi-doc/main/mozhi-registry.json?nocache=%ld' -o '%s' 2>/dev/null",
                                 (long)time(NULL), reg_dest);
                        system(cmd);

                        FILE* rf = fopen(reg_dest, "r");
                        if (rf) {
                            fseek(rf, 0, SEEK_END);
                            long rsz = ftell(rf);
                            fseek(rf, 0, SEEK_SET);
                            char* rsrc = static_cast<char*>(malloc(rsz + 1));
                            fread(rsrc, 1, rsz, rf);
                            rsrc[rsz] = 0;
                            fclose(rf);

                            char needle[300];
                            snprintf(needle, sizeof(needle), "\"name\": \"%s\"", pkg_name);
                            char* p = strstr(rsrc, needle);
                            if (p) {
                                char* inst = strstr(p, "\"install\":");
                                if (inst) {
                                    char* q1 = strchr(inst + 10, '"');
                                    if (q1) {
                                        char* q2 = strchr(q1 + 1, '"');
                                        if (q2) {
                                            size_t ilen = q2 - q1 - 1;
                                            char install_path[300];
                                            snprintf(install_path, sizeof(install_path), "%.*s", (int)ilen, q1 + 1);

                                            snprintf(dest, sizeof(dest), "./.mozhi/libs/%s", install_path);
                                            /* Create subdirectory */
                                            char mkdir_cmd[700];
                                            char dir_part[300];
                                            strncpy(dir_part, dest, sizeof(dir_part)-1);
                                            char* last_slash = strrchr(dir_part, '/');
                                            if (last_slash) {
                                                *last_slash = 0;
                                                snprintf(mkdir_cmd, sizeof(mkdir_cmd), "mkdir -p '%s'", dir_part);
                                                system(mkdir_cmd);
                                            }
                                            snprintf(url, sizeof(url),
                                                     "https://raw.githubusercontent.com/crossberry-in/mozhi-doc/main/libs/%s",
                                                     install_path);
                                            snprintf(cmd, sizeof(cmd), "curl -fsSL --max-time 10 '%s' -o '%s' 2>/dev/null", url, dest);
                                            ret = system(cmd);
                                            if (ret == 0) {
                                                FILE* cf = fopen(dest, "r");
                                                if (cf) {
                                                    fseek(cf, 0, SEEK_END);
                                                    long sz = ftell(cf);
                                                    fclose(cf);
                                                    if (sz > 10) {
                                                        strncpy(filepath, dest, sizeof(filepath) - 1);
                                                        found = 1;
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                            free(rsrc);
                        }
                    }
                }
            } else {
                /* Old-style: import name  (wildcard import into current scope) */
                /* 1. ./.mozhi/libs/<name>.mz */
                { char p[600]; snprintf(p, sizeof(p), "./.mozhi/libs/%s.mz", mod_name); TRY_PATH(p); }
                /* 2. ./.mozhi/libs/<name>/<name>.mz */
                { char p[600]; snprintf(p, sizeof(p), "./.mozhi/libs/%s/%s.mz", mod_name, mod_name); TRY_PATH(p); }
                /* 3. ./<name>.mz */
                { char p[600]; snprintf(p, sizeof(p), "./%s.mz", mod_name); TRY_PATH(p); }
                /* 4. ~/.mozhi/libs/<name>.mz */
                if (!found && home_path[0]) {
                    { char p[600]; snprintf(p, sizeof(p), "%s/%s.mz", home_path, mod_name); TRY_PATH(p); }
                }
                /* 5. ~/.mozhi/libs/<name>/<name>.mz */
                if (!found && home_path[0]) {
                    { char p[600]; snprintf(p, sizeof(p), "%s/%s/%s.mz", home_path, mod_name, mod_name); TRY_PATH(p); }
                }
                /* 6. ./mozhi_modules/<name>.mz */
                if (!found) { char p[600]; snprintf(p, sizeof(p), "./mozhi_modules/%s.mz", mod_name); TRY_PATH(p); }
                /* 7. ./src/<name>.mz */
                if (!found) { char p[600]; snprintf(p, sizeof(p), "./src/%s.mz", mod_name); TRY_PATH(p); }

                /* 8. Auto-download from GitHub */
                if (!found) {
                    mkdir("./.mozhi", 0755);
                    mkdir("./.mozhi/libs", 0755);
                    char url[600];
                    char dest[600];
                    snprintf(dest, sizeof(dest), "./.mozhi/libs/%s.mz", mod_name);
                    snprintf(url, sizeof(url),
                             "https://raw.githubusercontent.com/crossberry-in/mozhi-doc/main/libs/%s/%s.mz",
                             mod_name, mod_name);
                    char cmd[1200];
                    snprintf(cmd, sizeof(cmd), "curl -fsSL --max-time 10 '%s' -o '%s' 2>/dev/null", url, dest);
                    int ret = system(cmd);
                    if (ret == 0) {
                        FILE* cf = fopen(dest, "r");
                        if (cf) {
                            fseek(cf, 0, SEEK_END);
                            long sz = ftell(cf);
                            fclose(cf);
                            if (sz > 10) {
                                strncpy(filepath, dest, sizeof(filepath) - 1);
                                found = 1;
                            }
                        }
                    }
                }
            }
            } /* end !found: installed packages take priority */

            #undef TRY_PATH

            if (!found) {
                if (is_file_path) {
                    /* direct file-path import that could not be opened */
                    char err[512];
                    snprintf(err, sizeof(err),
                             "Cannot import '%s': file '%s' not found",
                             alias, pkg_name);
                    if (interp->diag) {
                        mz_diag_emit_code(interp->diag, "IMPORT001", node->token ? node->token->line : 0,
                                          node->token ? node->token->column : 0,
                                          node->token ? node->token->line : 0,
                                          node->token ? node->token->column + (int)strlen("import") - 1 : 0,
                                          "Cannot import '%s': file '%s' not found", alias, pkg_name);
                        mz_diag_set_help(interp->diag,
                                         "put '%s' next to your script or in ./.mozhi/libs/",
                                         pkg_name);
                    }
                    return object_error_new(err);
                }

                /* Package / module name that nothing resolved to. Point
                 * the user at the package manager. */
                const char* want = NULL;
                const char* shown = NULL;
                if (is_namespace_import) {
                    shown = alias;
                    want = (pkg_name[0] ? pkg_name : alias);
                } else {
                    shown = mod_name;
                    want = mod_name;
                }
                char err[512];
                snprintf(err, sizeof(err),
                         "Cannot import '%s': package '%s' is not installed",
                         shown, want);
                if (interp->diag) {
                    mz_diag_emit_code(interp->diag, "IMPORT001", node->token ? node->token->line : 0,
                                      node->token ? node->token->column : 0,
                                      node->token ? node->token->line : 0,
                                      node->token ? node->token->column + (int)strlen("import") - 1 : 0,
                                      "package '%s' is not installed", want);
                    mz_diag_set_help(interp->diag,
                                     "install it with: mz install %s\n"
                                     "  or from any Git repo: mz install @username/pkg_repo\n"
                                     "  built-in modules (no install needed): math, json, web, http, fs, db, template",
                                     want);
                }
                return object_error_new(err);
            }

            /* MZX library container: an installed package whose entry is
             * a verified binary module. Binds the OBJ_MODULE (namespace
             * semantics, same as source packages and native modules). */
            if (found && is_package && mzx_is_container_path(filepath)) {
                Object* mod = mzx_module_load(filepath);
                if (mod && mod->type == OBJ_ERROR) return mod;
                if (!mod) {
                    return object_error_new("binary module import failed");
                }
                const char* bind_name = (imp->import_alias && imp->import_alias[0])
                    ? imp->import_alias
                    : (alias[0] ? alias
                                : (is_namespace_import ? alias : mod_name));
                env_set(interp->env, bind_name, mod);
                return object_null_new();
            }

            /* Read the library file */
            FILE* f = fopen(filepath, "r");
            if (!f) {
                char err[600];
                snprintf(err, sizeof(err), "Cannot open '%s'", filepath);
                return object_error_new(err);
            }
            fseek(f, 0, SEEK_END);
            long size = ftell(f);
            fseek(f, 0, SEEK_SET);
            char* source = static_cast<char*>(malloc(size + 1));
            fread(source, 1, size, f);
            source[size] = 0;
            fclose(f);

            /* Parse the library file */
            Lexer* lex = lexer_new(source);
            Parser* parser = parser_new(lex);
            Program* prog = parser_parse_program(parser);

            Object* result = NULL;
            if (parser->error_count != 0) {
                char err[600];
                snprintf(err, sizeof(err), "Import '%s': parse error in %s", mod_name, filepath);
                result = object_error_new(err);
            } else {
                if (is_namespace_import || is_package) {
                    /* Packages and namespace imports load in a child
                     * environment and bind an OBJ_MODULE, so member access
                     * (`strings.reverse(...)`) works for bare `import x`
                     * just like it does for `import a from "x"`. */
                    const char* bind_name = (imp->import_alias && imp->import_alias[0])
                        ? imp->import_alias
                        : (alias[0] ? alias : mod_name);

                    /* Create a child environment for the module */
                    Environment* module_env = env_new(interp->env);

                    /* Publish the package root so file-path imports inside
                     * the package resolve relative to it, then restore. */
                    const char* saved_pkg_dir = mz_pkg_current_dir();
                    char pkg_dir_save[1024] = {0};
                    if (saved_pkg_dir) snprintf(pkg_dir_save, sizeof(pkg_dir_save), "%s", saved_pkg_dir);
                    if (is_package && pkg_info.root) mz_pkg_set_current_dir(pkg_info.root);

                    /* Save the current env, switch to the module env */
                    Environment* saved_env = interp->env;
                    interp->env = module_env;

                    /* Evaluate each statement in the module env */
                    ASTNode* stmt = prog->statements;
                    while (stmt) {
                        Object* r = eval_statement(interp, stmt);
                        if (r && r->type == OBJ_ERROR) {
                            result = r;
                            break;
                        }
                        if (r) object_free(r);
                        stmt = stmt->next;
                    }

                    /* Restore the outer env + package context */
                    interp->env = saved_env;
                    mz_pkg_set_current_dir(pkg_dir_save);

                    if (!result) {
                        /* Wrap the module env in an OBJ_MODULE and bind it.
                         * When the module source uses `pub fn` anywhere, only
                         * public functions are exported: accessing a private
                         * function through the module is a PKG011 error. */
                        int pub_count = 0;
                        char** pub_names = collect_public_fns(prog, &pub_count);
                        Object* mod_obj = object_module_new_ex(bind_name, module_env,
                                                               pub_names, pub_count,
                                                               pub_count > 0 ? 1 : 0);
                        env_set(interp->env, bind_name, mod_obj);
                    } else {
                        env_free(module_env);
                    }
                } else {
                    /* Old-style: evaluate in current env */
                    ASTNode* stmt = prog->statements;
                    while (stmt) {
                        Object* r = eval_statement(interp, stmt);
                        if (r && r->type == OBJ_ERROR) {
                            result = r;
                            break;
                        }
                        if (r) object_free(r);
                        stmt = stmt->next;
                    }
                }
            }

            parser_free(parser);
            lexer_free(lex);
            free(source);
            mz_pkg_info_free(&pkg_info);

            return result ? result : object_null_new();
        }
        
        case NODE_STRUCT:
        case NODE_ENUM:
        case NODE_TRAIT:
        case NODE_IMPL:
        case NODE_TRY:
        case NODE_DEFER:
            /* Parsed but not yet evaluated — no-op */
            return object_null_new();
        
        default:
            return eval_expression(interp, node);
    }
}

static Object* eval_prefix(Interpreter* interp, PrefixExpression* prefix) {
    Object* right = eval_expression(interp, prefix->operand);
    if (right->type == OBJ_ERROR) return right;
    
    switch (prefix->base.token->type) {
        case TOKEN_BANG:
            if (right->type == OBJ_BOOLEAN) {
                Object* result = object_boolean_new(!right->as.bool_val);
                object_free(right);
                return result;
            }
            if (right->type == OBJ_NULL) {
                object_free(right);
                return object_boolean_new(1);
            }
            object_free(right);
            return rt_error(interp, (ASTNode*)prefix, "RUNTIME001",
                        "Cannot apply '!' to non-boolean");
        
        case TOKEN_MINUS:
            if (right->type == OBJ_INT) {
                Object* result = object_int_new(-right->as.int_val);
                object_free(right);
                return result;
            }
            if (right->type == OBJ_FLOAT) {
                Object* result = object_float_new(-right->as.float_val);
                object_free(right);
                return result;
            }
            object_free(right);
            return rt_error(interp, (ASTNode*)prefix, "RUNTIME001",
                        "Cannot negate non-number");
        
        default:
            object_free(right);
            return rt_error(interp, (ASTNode*)prefix, "RUNTIME001",
                        "Unknown prefix operator");
    }
}

static Object* eval_infix(Interpreter* interp, InfixExpression* infix) {
    /* Null coalescing (??) is lazy: the right-hand expression is evaluated
     * only when the left-hand value is null. Valid falsy values — false,
     * 0, "" — are NOT null and are returned as-is. */
    if (infix->base.token->type == TOKEN_QUERY_QUERY) {
        Object* l = eval_expression(interp, infix->left);
        if (l->type == OBJ_ERROR) return l;
        if (l->type != OBJ_NULL) return l;
        safe_free(l);
        return eval_expression(interp, infix->right);
    }

    Object* left = eval_operand_fast(interp, infix->left);
    if (!left) left = eval_expression(interp, infix->left);
    if (left->type == OBJ_ERROR) return left;
    /* Short-circuit logic: 'and' skips the right side when the left is
     * falsy, 'or' skips it when the left is truthy. Idiomatic guards like
     * `i > 0 and arr[i - 1]` rely on the right side NOT being evaluated. */
    if (infix->base.token->type == TOKEN_AND || infix->base.token->type == TOKEN_OR) {
        int l_truthy = 0;
        if (left->type == OBJ_BOOLEAN) l_truthy = left->as.bool_val;
        else if (left->type == OBJ_INT) l_truthy = left->as.int_val != 0;
        else if (left->type == OBJ_FLOAT) l_truthy = left->as.float_val != 0;
        else if (left->type == OBJ_STRING) l_truthy = strlen(left->as.string_val) > 0;
        else if (left->type == OBJ_NULL) l_truthy = 0;
        else l_truthy = 1;

        if (infix->base.token->type == TOKEN_AND && !l_truthy) {
            safe_free(left);
            return object_boolean_new(0);
        }
        if (infix->base.token->type == TOKEN_OR && l_truthy) {
            safe_free(left);
            return object_boolean_new(1);
        }
        safe_free(left);

        Object* right = eval_expression(interp, infix->right);
        if (right->type == OBJ_ERROR) return right;
        int r_truthy = 0;
        if (right->type == OBJ_BOOLEAN) r_truthy = right->as.bool_val;
        else if (right->type == OBJ_INT) r_truthy = right->as.int_val != 0;
        else if (right->type == OBJ_FLOAT) r_truthy = right->as.float_val != 0;
        else if (right->type == OBJ_STRING) r_truthy = strlen(right->as.string_val) > 0;
        else if (right->type == OBJ_NULL) r_truthy = 0;
        else r_truthy = 1;
        safe_free(right);
        return object_boolean_new(r_truthy);
    }

    Object* right = eval_operand_fast(interp, infix->right);
    if (!right) right = eval_expression(interp, infix->right);
    if (right->type == OBJ_ERROR) {
        safe_free(left);
        return right;
    }
    
    /* Null comparisons: x == null, x != null (common for safe request data) */
    if (left->type == OBJ_NULL || right->type == OBJ_NULL) {
        MZTokenType op = infix->base.token->type;
        int l_null = left->type == OBJ_NULL;
        int r_null = right->type == OBJ_NULL;
        safe_free(left);
        safe_free(right);
        if (op == TOKEN_EQ) return object_boolean_new(l_null && r_null);
        if (op == TOKEN_NEQ) return object_boolean_new(!(l_null && r_null));
        return rt_error(interp, (ASTNode*)infix, "RUNTIME001",
                        "Cannot order null values");
    }

    /* Boolean equality: x == false, a != b (booleans) */
    if (left->type == OBJ_BOOLEAN && right->type == OBJ_BOOLEAN) {
        MZTokenType op = infix->base.token->type;
        int eq = left->as.bool_val == right->as.bool_val;
        safe_free(left);
        safe_free(right);
        if (op == TOKEN_EQ) return object_boolean_new(eq);
        if (op == TOKEN_NEQ) return object_boolean_new(!eq);
        return rt_error(interp, (ASTNode*)infix, "RUNTIME001",
                        "Cannot order boolean values");
    }

    if (left->type == OBJ_STRING && right->type == OBJ_STRING) {
        if (infix->base.token->type == TOKEN_PLUS) {
            /* v3.20.0 performance: single allocation, two exact copies.
             * The previous path malloc'd a temporary, snprintf-copied both
             * sides into it, strdup'd it again inside object_string_new and
             * freed the temporary — two allocations and two full copies per
             * concatenation. The payload contract is unchanged: a plain
             * NUL-terminated malloc'd char buffer owned by the Object. */
            const char* a = left->as.string_val;
            const char* b = right->as.string_val;
            size_t la = strlen(a);
            size_t lb = strlen(b);
            Object* obj = object_new(OBJ_STRING);
            obj->as.string_val = static_cast<char*>(malloc(la + lb + 1));
            memcpy(obj->as.string_val, a, la);
            memcpy(obj->as.string_val + la, b, lb);
            obj->as.string_val[la + lb] = 0;
            safe_free(left);
            safe_free(right);
            return obj;
        }
        /* String comparison */
        if (infix->base.token->type == TOKEN_EQ) {
            int cmp = strcmp(left->as.string_val, right->as.string_val) == 0;
            safe_free(left);
            safe_free(right);
            return object_boolean_new(cmp);
        }
        if (infix->base.token->type == TOKEN_NEQ) {
            int cmp = strcmp(left->as.string_val, right->as.string_val) != 0;
            safe_free(left);
            safe_free(right);
            return object_boolean_new(cmp);
        }
        if (infix->base.token->type == TOKEN_LT) {
            int cmp = strcmp(left->as.string_val, right->as.string_val) < 0;
            safe_free(left);
            safe_free(right);
            return object_boolean_new(cmp);
        }
        if (infix->base.token->type == TOKEN_GT) {
            int cmp = strcmp(left->as.string_val, right->as.string_val) > 0;
            safe_free(left);
            safe_free(right);
            return object_boolean_new(cmp);
        }
        if (infix->base.token->type == TOKEN_LTE) {
            int cmp = strcmp(left->as.string_val, right->as.string_val) <= 0;
            safe_free(left);
            safe_free(right);
            return object_boolean_new(cmp);
        }
        if (infix->base.token->type == TOKEN_GTE) {
            int cmp = strcmp(left->as.string_val, right->as.string_val) >= 0;
            safe_free(left);
            safe_free(right);
            return object_boolean_new(cmp);
        }
    }
    
    if (left->type != OBJ_INT && left->type != OBJ_FLOAT) {
        /* Equality across different types is false, not an error (Python
         * semantics) — package code compares untyped CLI/JSON values
         * against bool/string sentinels constantly. Ordering across types
         * stays an error. */
        if (infix->base.token->type == TOKEN_EQ) {
            safe_free(left);
            safe_free(right);
            return object_boolean_new(0);
        }
        if (infix->base.token->type == TOKEN_NEQ) {
            safe_free(left);
            safe_free(right);
            return object_boolean_new(1);
        }
        safe_free(left);
        safe_free(right);
        return rt_error(interp, (ASTNode*)infix, "RUNTIME001",
                        "Cannot perform arithmetic on non-numbers");
    }
    if (right->type != OBJ_INT && right->type != OBJ_FLOAT) {
        /* number compared against bool/string/null/etc. */
        if (infix->base.token->type == TOKEN_EQ) {
            safe_free(left);
            safe_free(right);
            return object_boolean_new(0);
        }
        if (infix->base.token->type == TOKEN_NEQ) {
            safe_free(left);
            safe_free(right);
            return object_boolean_new(1);
        }
        safe_free(left);
        safe_free(right);
        return rt_error(interp, (ASTNode*)infix, "RUNTIME001",
                        "Cannot compare numbers with non-numbers");
    }
    
    /* Integer fast path: both operands are 64-bit integers, so arithmetic
     * and comparisons run in exact integer arithmetic (no double detour —
     * doubles both cost speed and lose precision above 2^53). Operations
     * that exceed the 64-bit signed range are promoted to floating point
     * (documented numeric semantics: exact within int64, float beyond). */
    if (left->type == OBJ_INT && right->type == OBJ_INT) {
        long long a = left->as.int_val;
        long long b = right->as.int_val;
        MZTokenType op = infix->base.token->type;
        long long s = 0;
        int overflow = 0;
        safe_free(left);
        safe_free(right);
        switch (op) {
            case TOKEN_PLUS:
                overflow = __builtin_add_overflow(a, b, &s);
                if (overflow) return object_float_new((double)a + (double)b);
                return object_int_new(s);
            case TOKEN_MINUS:
                overflow = __builtin_sub_overflow(a, b, &s);
                if (overflow) return object_float_new((double)a - (double)b);
                return object_int_new(s);
            case TOKEN_ASTERISK:
                overflow = __builtin_mul_overflow(a, b, &s);
                if (overflow) return object_float_new((double)a * (double)b);
                return object_int_new(s);
            case TOKEN_SLASH:
                if (b == 0) {
                    return rt_error(interp, (ASTNode*)infix, "RUNTIME002",
                                    "Division by zero");
                }
                if (a == (-0x7fffffffffffffffLL - 1) && b == -1) {
                    return object_float_new(-(double)a);  /* INT64_MIN / -1 */
                }
                return object_int_new(a / b);
            case TOKEN_MODULO:
                if (b == 0) {
                    return rt_error(interp, (ASTNode*)infix, "RUNTIME002",
                                    "Division by zero");
                }
                if (a == (-0x7fffffffffffffffLL - 1) && b == -1) {
                    return object_int_new(0);
                }
                return object_int_new(a % b);
            case TOKEN_POWER:
                /* ** stays exact integer arithmetic when the result fits
                 * int64 (documented numeric semantics): fast_pow_ov computes
                 * the exact power with overflow detection — assembly on
                 * x86_64/aarch64, portable C elsewhere. Overflow, negative
                 * exponents and values outside the historical window fall
                 * back to the documented double path below. */
                if (b >= 0) {
                    int64_t p = 0;
                    if (fast_pow_ov(a, b, &p) == 0) {
                        double pd = (double)p;
                        if (pd >= -9.2e18 && pd <= 9.2e18) return object_int_new((long long)p);
                    }
                    double p2 = pow((double)a, (double)b);
                    if (p2 >= -9.2e18 && p2 <= 9.2e18) return object_int_new((long long)p2);
                    return object_float_new(p2);
                }
                {
                    double p2 = pow((double)a, (double)b);
                    if (p2 >= -9.2e18 && p2 <= 9.2e18) return object_int_new((long long)p2);
                    return object_float_new(p2);
                }
            case TOKEN_LT: return object_boolean_new(fast_int_lt(a, b));
            case TOKEN_GT: return object_boolean_new(fast_int_gt(a, b));
            case TOKEN_LTE: return object_boolean_new(fast_int_le(a, b));
            case TOKEN_GTE: return object_boolean_new(fast_int_ge(a, b));
            case TOKEN_EQ: return object_boolean_new(fast_int_eq(a, b));
            case TOKEN_NEQ: return object_boolean_new(fast_int_ne(a, b));
            default:
                /* operands were already released above — error out here */
                return rt_error(interp, (ASTNode*)infix, "RUNTIME001",
                                "Unknown operator");
        }
    }
    
    double l = left->type == OBJ_INT ? (double)left->as.int_val : left->as.float_val;
    double r = right->type == OBJ_INT ? (double)right->as.int_val : right->as.float_val;
    int is_float = left->type == OBJ_FLOAT || right->type == OBJ_FLOAT;
    
    Object* result;
    switch (infix->base.token->type) {
        case TOKEN_PLUS:
            result = is_float ? object_float_new(l + r) : object_int_new((long long)(l + r));
            break;
        case TOKEN_MINUS:
            result = is_float ? object_float_new(l - r) : object_int_new((long long)(l - r));
            break;
        case TOKEN_ASTERISK:
            result = is_float ? object_float_new(l * r) : object_int_new((long long)(l * r));
            break;
        case TOKEN_SLASH:
            if (r == 0) {
                object_free(left);
                object_free(right);
                return rt_error(interp, (ASTNode*)infix, "RUNTIME002",
                                "Division by zero");
            }
            result = is_float ? object_float_new(l / r) : object_int_new((long long)(l / r));
            break;
        case TOKEN_MODULO:
            if (r == 0) {
                object_free(left);
                object_free(right);
                return rt_error(interp, (ASTNode*)infix, "RUNTIME002",
                                "Division by zero");
            }
            result = object_int_new((int)l % (int)r);
            break;
        case TOKEN_POWER:
            result = is_float ? object_float_new(pow(l, r)) : object_int_new((int)pow(l, r));
            break;
        case TOKEN_LT:
            result = object_boolean_new(l < r);
            break;
        case TOKEN_GT:
            result = object_boolean_new(l > r);
            break;
        case TOKEN_LTE:
            result = object_boolean_new(l <= r);
            break;
        case TOKEN_GTE:
            result = object_boolean_new(l >= r);
            break;
        case TOKEN_EQ:
            result = object_boolean_new(l == r);
            break;
        case TOKEN_NEQ:
            result = object_boolean_new(l != r);
            break;
        case TOKEN_AND:
            result = object_boolean_new(l && r);
            break;
        case TOKEN_OR:
            result = object_boolean_new(l || r);
            break;
        default:
            safe_free(left);
            safe_free(right);
            return rt_error(interp, (ASTNode*)infix, "RUNTIME001",
                        "Unknown operator");
    }
    
    safe_free(left);
    safe_free(right);
    return result;
}

static Object* eval_power(Interpreter* interp, PowerExpression* power) {
    Object* left = eval_expression(interp, power->left);
    if (left->type == OBJ_ERROR) return left;
    
    Object* right = eval_expression(interp, power->right);
    if (right->type == OBJ_ERROR) {
        safe_free(left);
        return right;
    }
    
    if (left->type != OBJ_INT && left->type != OBJ_FLOAT) {
        safe_free(left);
        safe_free(right);
        return rt_error(interp, (ASTNode*)power, "RUNTIME001",
                        "Cannot perform power on non-numbers");
    }
    
    double l = left->type == OBJ_INT ? (double)left->as.int_val : left->as.float_val;
    double r = right->type == OBJ_INT ? (double)right->as.int_val : right->as.float_val;
    int is_float = left->type == OBJ_FLOAT || right->type == OBJ_FLOAT;
    
    safe_free(left);
    safe_free(right);
    if (is_float) return object_float_new(pow(l, r));
    {
        /* ** evaluates through double math (documented); the result keeps
         * the int type while it fits the 64-bit signed range. */
        double p = pow(l, r);
        if (p >= -9.2e18 && p <= 9.2e18) return object_int_new((long long)p);
        return object_float_new(p);
    }
}

static Object* eval_if(Interpreter* interp, IfExpression* if_expr) {
    Object* condition = eval_expression(interp, if_expr->condition);
    if (condition->type == OBJ_ERROR) return condition;
    
    int is_true = 0;
    if (condition->type == OBJ_BOOLEAN) {
        is_true = condition->as.bool_val;
    } else if (condition->type == OBJ_NULL) {
        is_true = 0;
    } else if (condition->type == OBJ_INT) {
        is_true = condition->as.int_val != 0;
    } else if (condition->type == OBJ_FLOAT) {
        is_true = condition->as.float_val != 0;
    } else if (condition->type == OBJ_STRING) {
        is_true = strlen(condition->as.string_val) > 0;
    }
    safe_free(condition);
    
    if (is_true) {
        return eval_block(interp, (BlockStatement*)if_expr->consequence);
    } else if (if_expr->alternative) {
        /* else if → nested NODE_IF */
        if (if_expr->alternative->type == NODE_IF) {
            return eval_if(interp, (IfExpression*)if_expr->alternative);
        }
        /* else → block */
        return eval_block(interp, (BlockStatement*)if_expr->alternative);
    }
    return object_null_new();
}

static Object* eval_while(Interpreter* interp, WhileExpression* while_expr) {
    while (1) {
        /* Fast guard first: `while IDENT OP IDENT|INT` evaluates the
         * comparison on raw int64 with borrowed references — no boolean
         * shell, no infix dispatch. Falls back to the generic evaluator
         * (same semantics, same diagnostics) for every other shape. */
        int is_true = 0;
        if (!loop_guard_eval(interp, while_expr->condition, &is_true)) {
            Object* condition = eval_expression(interp, while_expr->condition);
            if (condition->type == OBJ_ERROR) return condition;

            is_true = 0;
            if (condition->type == OBJ_BOOLEAN) {
                is_true = condition->as.bool_val;
            } else if (condition->type == OBJ_INT) {
                is_true = condition->as.int_val != 0;
            } else if (condition->type == OBJ_FLOAT) {
                is_true = condition->as.float_val != 0;
            }
            object_free(condition);
        }
        if (!is_true) break;
        
        Object* result = eval_block(interp, (BlockStatement*)while_expr->body);
        if (result->type == OBJ_BREAK) {
            object_free(result);
            break;
        }
        if (result->type == OBJ_CONTINUE) {
            object_free(result);
            continue;
        }
        if (result->type == OBJ_ERROR || result->type == OBJ_RETURN) {
            return result;
        }
        object_free(result);
    }
    return object_null_new();
}

static Object* eval_for(Interpreter* interp, ForExpression* for_expr) {
    Environment* old_env = interp->env;
    Environment* loop_env = env_new(old_env);
    env_set_loop_frame(loop_env);
    interp->env = loop_env;
    
    if (for_expr->initializer) {
        Object* init = eval_statement(interp, for_expr->initializer);
        if (init->type == OBJ_ERROR) {
            env_free(interp->env);
            interp->env = old_env;
            return init;
        }
        object_free(init);
    }
    
    while (1) {
        if (for_expr->condition) {
            int is_true = 0;
            if (!loop_guard_eval(interp, for_expr->condition, &is_true)) {
                Object* condition = eval_expression(interp, for_expr->condition);
                if (condition->type == OBJ_ERROR) {
                    env_free(interp->env);
                    interp->env = old_env;
                    return condition;
                }
                is_true = 0;
                if (condition->type == OBJ_BOOLEAN) {
                    is_true = condition->as.bool_val;
                } else if (condition->type == OBJ_INT) {
                    is_true = condition->as.int_val != 0;
                }
                object_free(condition);
            }
            if (!is_true) break;
        }
        
        Object* result = eval_block(interp, (BlockStatement*)for_expr->body);
        if (result->type == OBJ_BREAK) {
            object_free(result);
            break;
        }
        if (result->type == OBJ_CONTINUE) {
            object_free(result);
            goto increment;
        }
        if (result->type == OBJ_ERROR || result->type == OBJ_RETURN) {
            env_free(interp->env);
            interp->env = old_env;
            return result;
        }
        object_free(result);
        
        increment:
        if (for_expr->increment) {
            Object* inc = eval_expression(interp, for_expr->increment);
            if (inc->type == OBJ_ERROR) {
                env_free(interp->env);
                interp->env = old_env;
                return inc;
            }
            object_free(inc);
        }
    }
    
    env_free(interp->env);
    interp->env = old_env;
    return object_null_new();
}

static Object* eval_for_in(Interpreter* interp, ForInExpression* for_in) {
    Object* iterable = eval_expression(interp, for_in->iterable);
    if (iterable->type == OBJ_ERROR) return iterable;
    
    /* Iterate over map keys (JS Object.keys semantics) */
    if (iterable->type == OBJ_MAP) {
        int count = iterable->as.map.count;
        char** keys_copy = static_cast<char**>(malloc(sizeof(char*) * count));
        for (int i = 0; i < count; i++) {
            keys_copy[i] = strdup(iterable->as.map.keys[i]);
        }
        safe_free(iterable);

        Environment* old_env = interp->env;
        Environment* loop_env = env_new(old_env);
        env_set_loop_frame(loop_env);
        interp->env = loop_env;

        for (int i = 0; i < count; i++) {
            env_set(interp->env, for_in->variable, object_string_new(keys_copy[i]));

            Object* result = eval_block(interp, (BlockStatement*)for_in->body);
            if (result->type == OBJ_BREAK) {
                safe_free(result);
                break;
            }
            if (result->type == OBJ_CONTINUE) {
                safe_free(result);
                continue;
            }
            if (result->type == OBJ_ERROR || result->type == OBJ_RETURN) {
                env_free(interp->env);
                interp->env = old_env;
                for (int j = i; j < count; j++) free(keys_copy[j]);
                free(keys_copy);
                return result;
            }
            safe_free(result);
        }

        env_free(interp->env);
        interp->env = old_env;
        for (int i = 0; i < count; i++) free(keys_copy[i]);
        free(keys_copy);
        return object_null_new();
    }

    if (iterable->type != OBJ_ARRAY) {
        safe_free(iterable);
        return rt_error(interp, (ASTNode*)for_in, "RUNTIME001",
                        "For-in requires array or map");
    }
    
    /* Clone the array to avoid use-after-free when the source variable
     * gets reassigned inside the loop body */
    int count = iterable->as.array.count;
    Object** elems = (Object**)iterable->as.array.elements;
    
    /* Copy element pointers so we can iterate safely */
    Object** elems_copy = static_cast<Object**>(malloc(sizeof(Object*) * count));
    for (int i = 0; i < count; i++) {
        elems_copy[i] = object_clone(elems[i]);
    }
    
    /* Don't free the original iterable yet (might be shared) */
    safe_free(iterable);
    
    Environment* old_env = interp->env;
    Environment* loop_env = env_new(old_env);
    env_set_loop_frame(loop_env);
    interp->env = loop_env;
    
    for (int i = 0; i < count; i++) {
        env_set(interp->env, for_in->variable, elems_copy[i]);
        
        Object* result = eval_block(interp, (BlockStatement*)for_in->body);
        if (result->type == OBJ_BREAK) {
            safe_free(result);
            break;
        }
        if (result->type == OBJ_CONTINUE) {
            safe_free(result);
            continue;
        }
        if (result->type == OBJ_ERROR || result->type == OBJ_RETURN) {
            env_free(interp->env);
            interp->env = old_env;
            /* Free remaining elements */
            for (int j = i + 1; j < count; j++) safe_free(elems_copy[j]);
            free(elems_copy);
            return result;
        }
        safe_free(result);
    }
    
    env_free(interp->env);
    interp->env = old_env;
    free(elems_copy);
    return object_null_new();
}

static Object* eval_function(Interpreter* interp, FunctionLiteral* fn) {
    return object_function_new(fn, interp->env);
}

/*
 * Call a function object (OBJ_FUNCTION or OBJ_BUILTIN) with already-evaluated
 * arguments. CONSUMES the args (they are bound into the call env / freed).
 * Returns a newly owned Object. Used by eval_call and by native modules
 * (via interpreter_call_function) to invoke Mozhi callbacks.
 */
/* Call-depth guard: runaway recursion previously reached a C-stack
 * SIGSEGV (~100k frames). The limit is calibrated far above normal use
 * (the deep-recursion benchmark needs 500 frames) and turns the crash
 * into a RUNTIME006 diagnostic. */
#define MZ_MAX_CALL_DEPTH 8000
static int g_call_depth = 0;

/* Bind call arguments to a function definition. Every Mozhi call path
 * (plain calls, class constructors, module-member functions) shares this
 * arity model:
 *
 *   - parameters without a default are REQUIRED;
 *   - a parameter with a default is filled when its argument is omitted;
 *     defaults are evaluated once per invocation, in parameter order,
 *     inside the call environment (so a default may reference earlier
 *     parameters: fn f(a, b = a * 2));
 *   - "...rest" (always last) collects surplus arguments into a standard
 *     Mozhi array; zero surplus arguments is fine;
 *   - surplus arguments without a rest parameter are an error;
 *   - omitted arguments are distinct from an explicit null argument.
 *
 * Violations produce RUNTIME010 ("wrong number of arguments") with the
 * function name, expected count, actual count and the call site when
 * available — a controlled language error, never an out-of-bounds read.
 *
 * OWNERSHIP: always consumes `args` (the array shell). On success every
 * argument reference has been transferred to `call_env` / the rest array.
 * On error all argument references are released. Returns NULL on success,
 * or an OBJ_ERROR. */
static Object* bind_function_args(Interpreter* interp,
                                  FunctionLiteral* def,
                                  const char* kind,       /* "function" / "constructor" */
                                  const char* display_name,
                                  Object** args, int arg_count,
                                  ASTNode* callsite,
                                  Environment* call_env) {
    int required = 0;
    for (int i = 0; i < def->param_count; i++) {
        if (!def->param_defaults || !def->param_defaults[i]) required = i + 1;
    }

    if (arg_count < required) {
        for (int i = 0; i < arg_count; i++) object_free(args[i]);
        free(args);
        return rt_error(interp, callsite, "RUNTIME010",
                        "%s '%s' expects %s%d argument%s, got %d",
                        kind, display_name,
                        required < def->param_count ? "at least " : "",
                        required, required == 1 ? "" : "s", arg_count);
    }
    if (!def->rest_param_name && arg_count > def->param_count) {
        for (int i = 0; i < arg_count; i++) object_free(args[i]);
        free(args);
        return rt_error(interp, callsite, "RUNTIME010",
                        "%s '%s' expects at most %d argument%s, got %d",
                        kind, display_name, def->param_count,
                        def->param_count == 1 ? "" : "s", arg_count);
    }

    /* Required positional parameters (transfers each argument reference). */
    for (int i = 0; i < required; i++) {
        env_set(call_env, def->param_names[i], args[i]);
    }

    /* Defaulted parameters: evaluate once per invocation, in order, with
     * the call environment current so defaults can read earlier params. */
    for (int i = required; i < def->param_count; i++) {
        if (i < arg_count) {
            env_set(call_env, def->param_names[i], args[i]);
            continue;
        }
        Environment* saved_env = interp->env;
        interp->env = call_env;
        Object* val = eval_expression(interp, def->param_defaults[i]);
        interp->env = saved_env;
        if (val->type == OBJ_ERROR) {
            for (int j = i; j < arg_count; j++) object_free(args[j]);
            free(args);
            return val;
        }
        env_set(call_env, def->param_names[i], val);
    }

    /* Rest parameter: collect surplus arguments into a standard array. */
    if (def->rest_param_name) {
        int rest_count = arg_count > def->param_count ? arg_count - def->param_count : 0;
        Object* rest = object_array_new(rest_count);
        for (int i = def->param_count; i < arg_count; i++) {
            ((Object**)rest->as.array.elements)[i - def->param_count] = args[i];
        }
        env_set(call_env, def->rest_param_name, rest);
    }
    free(args);
    return NULL;
}

static Object* call_function_object_impl(Interpreter* interp, Object* fn_obj,
                                         Object** args, int arg_count,
                                         ASTNode* callsite);

/* Call a function object with a recursion-depth guard. */
static Object* call_function_object(Interpreter* interp, Object* fn_obj,
                                    Object** args, int arg_count,
                                    ASTNode* callsite) {
    if (g_call_depth >= MZ_MAX_CALL_DEPTH) {
        for (int i = 0; i < arg_count; i++) safe_free(args[i]);
        free(args);
        return rt_error(interp, callsite, "RUNTIME006",
                        "Stack overflow: recursion exceeded %d nested calls",
                        MZ_MAX_CALL_DEPTH);
    }
    g_call_depth++;
    Object* r = call_function_object_impl(interp, fn_obj, args, arg_count, callsite);
    g_call_depth--;
    return r;
}

static Object* call_function_object_impl(Interpreter* interp, Object* fn_obj,
                                         Object** args, int arg_count,
                                         ASTNode* callsite) {
    Object* result;
    
    if (fn_obj->type == OBJ_BUILTIN) {
        Object* arg_array = object_array_new(arg_count);
        Object** arr_elems = (Object**)arg_array->as.array.elements;
        for (int i = 0; i < arg_count; i++) {
            arr_elems[i] = args[i];
        }
        
        BuiltinFn fn = fn_obj->as.builtin.fn;
        if (!fn) {
            for (int i = 0; i < builtin_count; i++) {
                if (strcmp(builtins[i].name, fn_obj->as.builtin.name) == 0) {
                    fn = builtins[i].fn;
                    break;
                }
            }
        }
        
        if (fn) {
            result = fn(arg_array);
        } else {
            result = rt_error(interp, NULL, "NAME002",
                          "Unknown builtin function");
        }
        /* Release every argument reference (ref-counted objects just
         * decrement; scalars are freed). */
        Object** aelems = (Object**)arg_array->as.array.elements;
        for (int i = 0; i < arg_array->as.array.count; i++) {
            object_free(aelems[i]);
        }
        free(arg_array->as.array.elements);
        free(arg_array);
        free(args);
        safe_free(fn_obj);
        return result;
    }
    
    if (fn_obj->type == OBJ_CLASS) {
        Object* instance = object_new(OBJ_INSTANCE);
        instance->as.instance.class_name = strdup(fn_obj->as.class_data.name);
        instance->as.instance.fields = NULL;
        instance->as.instance.field_count = 0;
        
        Object** methods = fn_obj->as.class_data.methods;
        int method_count = fn_obj->as.class_data.method_count;
        int args_consumed = 0;   /* bind_function_args owns args once called */
        
        for (int i = 0; i < method_count; i += 2) {
            char* method_name = methods[i]->as.string_val;
            Object* method = methods[i + 1];
            
            if (strcmp(method_name, "init") == 0 && method->type == OBJ_FUNCTION) {
                FunctionLiteral* init_fn = method->as.function.def;
                Environment* init_env = env_new(method->as.function.env);
                env_set(init_env, "self", instance);
                
                /* Constructor arguments go through the shared arity model:
                 * wrong counts are RUNTIME010, defaults/rest apply. */
                Object* bind_err = bind_function_args(interp, init_fn, "constructor",
                                                      fn_obj->as.class_data.name,
                                                      args, arg_count, callsite,
                                                      init_env);
                args_consumed = 1;
                if (bind_err) {
                    env_free(init_env);
                    object_free(instance);
                    object_free(fn_obj);
                    return bind_err;
                }
                
                Environment* old_env = interp->env;
                interp->env = init_env;
                eval_block(interp, (BlockStatement*)init_fn->body);
                interp->env = old_env;
                env_free(init_env);
            }
        }
        
        instance->as.instance.methods = methods;
        instance->as.instance.method_count = method_count;
        
        if (!args_consumed) {
            /* No init method ran: release the argument references here. */
            for (int i = 0; i < arg_count; i++) object_free(args[i]);
            free(args);
        }
        object_free(fn_obj);
        return instance;
    }
    
    if (fn_obj->type == OBJ_NATIVE) {
        /* Native objects with a "call" method are callable, e.g. the
         * middleware `next` continuation: next() advances the chain. */
        const NativeDef* ndef = fn_obj->as.native.def;
        const NativeMethod* nm = NULL;
        if (ndef && ndef->methods) {
            for (int i = 0; i < ndef->method_count; i++) {
                if (strcmp(ndef->methods[i].name, "call") == 0) { nm = &ndef->methods[i]; break; }
            }
        }
        if (nm) {
            Object* arg_array = object_array_new(arg_count + 1);
            Object** arr_elems = (Object**)arg_array->as.array.elements;
            arr_elems[0] = fn_obj;
            for (int i = 0; i < arg_count; i++) arr_elems[i + 1] = args[i];
            Object* result = nm->fn(arg_array);
            for (int i = 0; i < arg_count; i++) {
                if (args[i] != result) object_free(args[i]);
            }
            free(arg_array->as.array.elements);
            free(arg_array);
            free(args);
            safe_free(fn_obj);
            return result;
        }
        safe_free(fn_obj);
        for (int i = 0; i < arg_count; i++) safe_free(args[i]);
        free(args);
        return rt_error(interp, NULL, "RUNTIME007",
                        "Native object is not callable");
    }
    
    if (fn_obj->type != OBJ_FUNCTION) {
        safe_free(fn_obj);
        for (int i = 0; i < arg_count; i++) safe_free(args[i]);
        free(args);
        return rt_error(interp, NULL, "RUNTIME007",
                        "Not a function");
    }
    
    FunctionLiteral* fn_def = fn_obj->as.function.def;
    Environment* fn_env = fn_obj->as.function.env;
    Environment* call_env = env_new(fn_env);
    
    /* Arity validation + parameter binding (defaults, rest) — shared with
     * constructors and module-member calls. Wrong argument counts are a
     * controlled RUNTIME010 error, never an out-of-bounds stack read. */
    const char* display_name = fn_def->name ? fn_def->name : "anonymous function";
    Object* bind_err = bind_function_args(interp, fn_def, "function", display_name,
                                          args, arg_count, callsite, call_env);
    if (bind_err) {
        env_free(call_env);
        object_free(fn_obj);
        return bind_err;
    }
    
    Environment* old_env = interp->env;
    interp->env = call_env;
    
    result = eval_block(interp, (BlockStatement*)fn_def->body);
    
    interp->env = old_env;

    /* Capture the returned value BEFORE env_free(call_env). When the
     * returned object is a DIRECT binding of the call frame (the builder
     * pattern: `m = {}; ...; return m`), ownership is transferred by
     * unbinding it from the frame — the caller receives THAT object and
     * mutations stay visible through references stored during the call.
     * Immutable scalars are handed over with their existing reference
     * (strings since v3.20.0; INT/FLOAT already shared through
     * object_clone) so env_free cannot affect data the caller holds —
     * mutable aggregates from nested reads are still deep-cloned. */
    Object* retval = NULL;
    int is_return = (result->type == OBJ_RETURN);
    if (is_return) {
        retval = result->as.return_val.value;
        result->as.return_val.value = NULL;  /* prevent wrapper from freeing it */
        object_free(result);                 /* frees only the OBJ_RETURN wrapper */
        if (retval) {
            if (retval->type == OBJ_MAP || retval->type == OBJ_ARRAY) {
                Object* moved = env_take_local(call_env, retval);
                if (!moved) {
                    Object* owned = object_clone(retval);
                    retval = owned;
                }
            } else if (retval->type == OBJ_STRING) {
                /* v3.20.0 performance: strings are immutable (no in-place
                 * mutation exists), so sharing the shell is observationally
                 * identical to the previous deep clone — the same sharing
                 * rule object_clone already applies to INT/FLOAT. Reference
                 * counts keep the object alive after env_free(call_env). */
                /* hand the shell over with its existing reference */
            } else {
                Object* owned = object_clone(retval);
                retval = owned;
            }
        }
    }

    env_free(call_env);
    object_free(fn_obj);
    /* args shell was consumed by bind_function_args — nothing to free. */

    if (is_return) {
        return retval;
    }
    return result;
}

/* Public API for native modules: call a Mozhi function with arguments.
 * CONSUMES args (transfers ownership). Returns newly owned Object.
 * The function object is cloned (shallow) first so callers may keep
 * their stored reference valid across calls. */
Object* interpreter_call_function(struct Interpreter* interp, Object* fn,
                                  Object** args, int argc) {
    if (!fn) {
        for (int i = 0; i < argc; i++) safe_free(args[i]);
        free(args);
        return object_error_new("interpreter_call_function: null function");
    }
    Object* fn_clone = object_clone(fn);
    return call_function_object(interp, fn_clone, args, argc, NULL);
}

static Object* eval_call(Interpreter* interp, CallExpression* call) {
    Object* fn_obj = eval_expression(interp, call->function);
    if (fn_obj->type == OBJ_ERROR) return fn_obj;
    
    /* v3.20.0 performance: literal and identifier arguments skip the
     * generic dispatcher via eval_operand_fast (NULL falls back to the
     * identical generic path). The args array stays heap-allocated: the
     * call machinery owns and frees it, so stack storage is not safe
     * here. */
    Object** args = static_cast<Object**>(malloc(sizeof(Object*) * call->arg_count));
    ASTNode* arg_expr = call->arguments;
    for (int i = 0; i < call->arg_count; i++) {
        args[i] = eval_operand_fast(interp, arg_expr);
        if (!args[i]) args[i] = eval_expression(interp, arg_expr);
        if (args[i]->type == OBJ_ERROR) {
            Object* err = args[i];  /* Save before freeing args array */
            for (int j = 0; j < i; j++) safe_free(args[j]);
            free(args);
            safe_free(fn_obj);
            return err;
        }
        arg_expr = arg_expr->next;
    }
    
    return call_function_object(interp, fn_obj, args, call->arg_count, (ASTNode*)call);
}

static Object* eval_array(Interpreter* interp, ArrayLiteral* arr) {
    int count = arr->count;
    Object* array = object_array_new(count);
    Object** elements = (Object**)array->as.array.elements;
    ASTNode* elem = arr->elements;
    for (int i = 0; i < count; i++) {
        elements[i] = eval_expression(interp, elem);
        if (elements[i]->type == OBJ_ERROR) {
            Object* err = elements[i];   /* save before freeing the array */
            for (int j = 0; j < i; j++) object_free(elements[j]);
            free(elements);
            array->as.array.elements = NULL;
            object_free(array);
            return err;
        }
        elem = elem->next;
    }
    return array;
}

static Object* eval_index(Interpreter* interp, IndexExpression* idx) {
    Object* left = eval_expression(interp, idx->left);
    if (left->type == OBJ_ERROR) return left;
    
    Object* index = eval_expression(interp, idx->index);
    if (index->type == OBJ_ERROR) {
        safe_free(left);
        return index;
    }
    
    /* String indexing: text[0] returns a 1-char string */
    if (left->type == OBJ_STRING) {
        if (index->type != OBJ_INT) {
            safe_free(left);
            safe_free(index);
            return rt_error(interp, (ASTNode*)idx, "RUNTIME001",
                        "String index must be integer");
        }
        int i = index->as.int_val;
        int len = strlen(left->as.string_val);
        if (i < 0 || i >= len) {
            safe_free(left);
            safe_free(index);
            return rt_error(interp, (ASTNode*)idx, "RUNTIME003",
                        "String index out of bounds");
        }
        char buf[2] = { left->as.string_val[i], 0 };
        Object* result = object_string_new(buf);
        safe_free(left);
        safe_free(index);
        return result;
    }
    
    /* Map indexing: map["key"] returns the value (null if missing) */
    if (left->type == OBJ_MAP) {
        if (index->type != OBJ_STRING) {
            safe_free(left);
            safe_free(index);
            return rt_error(interp, (ASTNode*)idx, "RUNTIME001",
                        "Map index must be a string key");
        }
        Object* val = map_get(left, index->as.string_val);
        Object* result;
        if (!val) {
            result = object_null_new();   /* missing key -> null (safe read) */
        } else if (val->type == OBJ_ARRAY || val->type == OBJ_MAP) {
            val->ref_count++;             /* reference types stay shared */
            result = val;
        } else {
            result = object_clone(val);
        }
        safe_free(left);
        safe_free(index);
        return result;
    }
    
    if (left->type != OBJ_ARRAY) {
        safe_free(left);
        safe_free(index);
        return rt_error(interp, (ASTNode*)idx, "RUNTIME001",
                        "Index operator not supported");
    }
    
    if (index->type != OBJ_INT) {
        safe_free(left);
        safe_free(index);
        return rt_error(interp, (ASTNode*)idx, "RUNTIME001",
                        "Index must be integer");
    }
    
    int i = index->as.int_val;
    if (i < 0 || i >= left->as.array.count) {
        safe_free(left);
        safe_free(index);
        return rt_error(interp, (ASTNode*)idx, "RUNTIME003",
                        "Index out of bounds");
    }
    
    Object** elems = (Object**)left->as.array.elements;
    Object* result = object_clone(elems[i]);
    safe_free(left);
    safe_free(index);
    return result;
}

/*
 * Resolve the exact element slot (Object**) that an assignment target refers
 * to, so `a[i] = v`, `m["k"] = v`, `m.k = v` and nested chains mutate the
 * container in place.
 *
 * Supported targets:
 *   NODE_INDEX      -> array[i] | map["key"]   (chains supported)
 *   NODE_METHOD_CALL with arg_count==0 -> map.key (chains supported)
 *
 * On success returns the address of the element pointer to write into and
 * leaves *err as NULL. On failure returns NULL and sets *err to an
 * OBJ_ERROR object (caller must return it, not free it).
 */
static Object** resolve_value_slot(Interpreter* interp, ASTNode* target, Object** err);

/* Resolve the parent container of a slot target. Returns the container
 * object (raw, shared) or NULL with *err set. */
static Object* resolve_slot_parent(Interpreter* interp, ASTNode* node, Object** err) {
    if (node->type == NODE_IDENTIFIER) {
        Identifier* ident = (Identifier*)node;
        Object* parent = env_get(interp->env, ident->base.token->literal);
        if (!parent) { *err = object_error_new("Undefined variable"); return NULL; }
        return parent;
    }
    if (node->type == NODE_INDEX || node->type == NODE_METHOD_CALL) {
        Object** slot = resolve_value_slot(interp, node, err);
        if (!slot || *err) return NULL;
        return *slot;
    }
    if (node->type == NODE_CALL) {
        /* e.g. fn()[0] = x is not supported, but parse data from a call:
         * req.json()["a"] = 1 — evaluate the call and use its result. */
        Object* v = eval_expression(interp, node);
        if (v->type == OBJ_ERROR) { *err = v; return NULL; }
        if (v->type != OBJ_MAP && v->type != OBJ_ARRAY) {
            *err = object_error_new("Assignment target is not a container");
            return NULL;
        }
        /* NOTE: the returned container is owned by us; the slot lives inside
         * it. Caller must use it before freeing. We intentionally leak-free
         * by transferring ownership into the interpreter's env under a
         * reserved name so it lives as long as the env. */
        static int tmp_counter = 0;
        char tmpname[64];
        snprintf(tmpname, sizeof(tmpname), "@tmp%d", tmp_counter++);
        env_set(interp->env, tmpname, v);
        return v;
    }
    *err = object_error_new("Invalid assignment target");
    return NULL;
}

static Object** resolve_value_slot(Interpreter* interp, ASTNode* target, Object** err) {
    *err = NULL;

    if (target->type == NODE_METHOD_CALL) {
        MethodCallExpression* mc = (MethodCallExpression*)target;
        if (mc->arg_count != 0) {
            *err = object_error_new("Invalid assignment target");
            return NULL;
        }
        /* Property access: parent.method */
        Object* parent = resolve_slot_parent(interp, mc->object, err);
        if (!parent || *err) return NULL;
        if (parent->type != OBJ_MAP) {
            *err = object_error_new("Cannot assign to property of non-map value");
            return NULL;
        }
        const char* key = mc->method;
        /* Find existing key slot or create one */
        for (int i = 0; i < parent->as.map.count; i++) {
            if (strcmp(parent->as.map.keys[i], key) == 0) {
                return &parent->as.map.values[i];
            }
        }
        /* Create the key (JS-like: assignment creates missing keys) */
        map_set(parent, key, object_null_new());
        for (int i = 0; i < parent->as.map.count; i++) {
            if (strcmp(parent->as.map.keys[i], key) == 0) {
                return &parent->as.map.values[i];
            }
        }
        *err = object_error_new("Map insert failed");
        return NULL;
    }

    if (target->type != NODE_INDEX) {
        *err = object_error_new("Invalid assignment target");
        return NULL;
    }
    IndexExpression* idx = (IndexExpression*)target;

    Object* index = eval_expression(interp, idx->index);
    if (index->type == OBJ_ERROR) { *err = index; return NULL; }

    Object* parent = resolve_slot_parent(interp, idx->left, err);
    if (!parent || *err) { safe_free(index); return NULL; }

    if (parent->type == OBJ_MAP) {
        if (index->type != OBJ_STRING) {
            safe_free(index);
            *err = object_error_new("Map index must be a string key");
            return NULL;
        }
        const char* key = index->as.string_val;
        for (int i = 0; i < parent->as.map.count; i++) {
            if (strcmp(parent->as.map.keys[i], key) == 0) {
                safe_free(index);
                return &parent->as.map.values[i];
            }
        }
        map_set(parent, key, object_null_new());
        for (int i = 0; i < parent->as.map.count; i++) {
            if (strcmp(parent->as.map.keys[i], key) == 0) {
                safe_free(index);
                return &parent->as.map.values[i];
            }
        }
        safe_free(index);
        *err = object_error_new("Map insert failed");
        return NULL;
    }

    if (parent->type != OBJ_ARRAY) {
        safe_free(index);
        *err = object_error_new("Index target is not an array");
        return NULL;
    }
    if (index->type != OBJ_INT) {
        safe_free(index);
        *err = object_error_new("Index must be integer");
        return NULL;
    }
    int i = index->as.int_val;
    safe_free(index);
    if (i < 0) { *err = object_error_new("Index out of bounds"); return NULL; }
    if (i >= parent->as.array.count) {
        *err = object_error_new("Index out of bounds");
        return NULL;
    }
    return &parent->as.array.elements[i];
}

static Object* eval_match(Interpreter* interp, MatchExpression* match) {
    Object* value = eval_expression(interp, match->value);
    if (value->type == OBJ_ERROR) return value;
    
    ASTNode* case_node = match->cases;
    while (case_node) {
        CaseClause* case_clause = (CaseClause*)case_node;
        Object* pattern = eval_expression(interp, case_clause->pattern);
        if (pattern->type == OBJ_ERROR) {
            object_free(value);
            return pattern;
        }
        
        int match_found = 0;
        if (value->type == OBJ_INT && pattern->type == OBJ_INT) {
            match_found = value->as.int_val == pattern->as.int_val;
        } else if (value->type == OBJ_STRING && pattern->type == OBJ_STRING) {
            match_found = strcmp(value->as.string_val, pattern->as.string_val) == 0;
        } else if (value->type == OBJ_BOOLEAN && pattern->type == OBJ_BOOLEAN) {
            match_found = value->as.bool_val == pattern->as.bool_val;
        }
        
        object_free(pattern);
        
        if (match_found) {
            safe_free(value);
            /* Body can be a block { } or a single expression */
            if (case_clause->body->type == NODE_BLOCK) {
                return eval_block(interp, (BlockStatement*)case_clause->body);
            }
            return eval_expression(interp, case_clause->body);
        }
        
        case_node = case_node->next;
    }
    
    if (match->default_case) {
        safe_free(value);
        if (match->default_case->type == NODE_BLOCK) {
            return eval_block(interp, (BlockStatement*)match->default_case);
        }
        return eval_expression(interp, match->default_case);
    }
    
    object_free(value);
    return object_null_new();
}

static Object* eval_map(Interpreter* interp, MapLiteral* node) {
    Object* map = object_map_new();
    ASTNode* key_node = node->keys;
    ASTNode* val_node = node->values;
    for (int i = 0; i < node->count; i++) {
        /* Keys: identifiers are used literally, strings for dynamic keys */
        const char* key = NULL;
        char* owned_key = NULL;
        if (key_node->type == NODE_IDENTIFIER) {
            key = key_node->token->literal;
        } else if (key_node->type == NODE_STRING) {
            key = ((StringLiteral*)key_node)->value;
        } else {
            Object* kv = eval_expression(interp, key_node);
            if (kv->type == OBJ_ERROR) { object_free(map); return kv; }
            if (kv->type == OBJ_STRING) { owned_key = strdup(kv->as.string_val); }
            object_free(kv);
            key = owned_key;
        }
        if (!key) { object_free(map); return object_error_new("Map keys must be strings"); }

        Object* value = eval_expression(interp, val_node);
        if (value->type == OBJ_ERROR) {
            free(owned_key);
            object_free(map);
            return value;
        }
        map_set(map, key, value);   /* map_set takes ownership of value */
        free(owned_key);
        key_node = key_node->next;
        val_node = val_node->next;
    }
    return map;
}

static Object* eval_expression(Interpreter* interp, ASTNode* node) {
    if (!node) return object_null_new();
    { Object* fuel_err = fuel_check(interp, node); if (fuel_err) return fuel_err; }
    
    switch (node->type) {
        case NODE_INTEGER:
            return object_int_new(((IntegerLiteral*)node)->value);
        
        case NODE_FLOAT:
            return object_float_new(((FloatLiteral*)node)->value);
        
        case NODE_STRING:
            return object_string_new(((StringLiteral*)node)->value);
        
        case NODE_INTERPOLATED: {
            InterpolatedString* is = (InterpolatedString*)node;
            return object_string_new(is->value);
        }
        
        case NODE_BOOLEAN:
            return object_boolean_new(((ASTNode*)node)->token->type == TOKEN_TRUE ? 1 : 0);
        
        case NODE_NULL:
            return object_null_new();
        
        case NODE_IDENTIFIER: {
            Identifier* ident = (Identifier*)node;
            const char* name = ident->base.token->literal;
            /* User variables shadow builtins: resolve from the environment
             * FIRST so parameters/locals named like builtins (input, len,
             * str, ...) bind to the user value. Builtins are only a
             * fallback for names not defined by the program. */
            Object* val = env_get(interp->env, name);
            if (!val) {
                for (int i = 0; i < builtin_count; i++) {
                    if (strcmp(builtins[i].name, name) == 0) {
                        return object_builtin_new(name);
                    }
                }
                if (interp->diag) {
                    /* Suggest the closest known name: walk visible scopes
                     * and the builtins table with a small edit distance. */
                    char best[128] = {0};
                    int best_dist = 4; /* only suggestions within distance 2 */
                    for (Environment* e = interp->env; e && best_dist > 1; e = e->outer) {
                        for (EnvEntry* en = e->entries; en; en = en->next) {
                            if (!en->name) continue;
                            int d = mz_edit_distance(name, en->name);
                            if (d < best_dist) { best_dist = d; snprintf(best, sizeof(best), "%s", en->name); }
                        }
                    }
                    for (int i = 0; i < builtin_count && best_dist > 1; i++) {
                        int d = mz_edit_distance(name, builtins[i].name);
                        if (d < best_dist) { best_dist = d; snprintf(best, sizeof(best), "%s", builtins[i].name); }
                    }
                    int line = node && node->token ? node->token->line : 0;
                    int col = node && node->token ? node->token->column : 0;
                    if (line > 0) {
                        mz_diag_emit_code(interp->diag, "NAME001", line, col, line,
                                          col + (int)strlen(name) - 1,
                                          "Undefined variable: %s", name);
                    } else {
                        mz_diag_emit_code(interp->diag, "NAME001", 0, 0, 0, 0,
                                          "Undefined variable: %s", name);
                    }
                    if (best[0])
                        mz_diag_set_help(interp->diag,
                                         "a variable named '%s' does not exist in this scope — did you mean '%s'?",
                                         name, best);
                    else
                        mz_diag_set_help(interp->diag,
                                         "declare it first, e.g. 'let %s = ...', or check for typos",
                                         name);
                }
                return object_error_new("Undefined variable");
            }
            /* Every value is returned shared: the caller owns exactly one
             * reference (released with object_free) and the environment
             * keeps its own. Scalars are immutable in Mozhi (no in-place
             * numeric/string mutation exists), and arrays/maps were always
             * shared reference types, so this is observationally identical
             * to cloning — without the malloc per read. */
            val->ref_count++;
            return val;
        }
        
        case NODE_PREFIX:
            return eval_prefix(interp, (PrefixExpression*)node);
        
        case NODE_INFIX:
            return eval_infix(interp, (InfixExpression*)node);
        
        case NODE_POWER:
            return eval_power(interp, (PowerExpression*)node);
        
        case NODE_IF:
            return eval_if(interp, (IfExpression*)node);
        
        case NODE_WHILE:
            return eval_while(interp, (WhileExpression*)node);
        
        case NODE_FOR:
            return eval_for(interp, (ForExpression*)node);
        
        case NODE_FOR_IN:
            return eval_for_in(interp, (ForInExpression*)node);
        
        case NODE_FUNCTION:
            return eval_function(interp, (FunctionLiteral*)node);
        
        case NODE_FUNC: {
            FuncDeclaration* fn = (FuncDeclaration*)node;
            FunctionLiteral* func_def = (FunctionLiteral*)ast_node_new(NODE_FUNCTION, node->token);
            func_def->parameters = NULL;
            func_def->param_names = fn->param_names;
            func_def->param_count = fn->param_count;
            func_def->body = fn->body;
            func_def->is_public = fn->is_public;
            return object_function_new(func_def, interp->env);
        }
        
        case NODE_CALL:
            return eval_call(interp, (CallExpression*)node);
        
        case NODE_ARRAY:
            return eval_array(interp, (ArrayLiteral*)node);
        
        case NODE_MAP:
            return eval_map(interp, (MapLiteral*)node);
        
        case NODE_INDEX:
            return eval_index(interp, (IndexExpression*)node);
        
        case NODE_MATCH:
            return eval_match(interp, (MatchExpression*)node);
        
        case NODE_ASSIGN: {
            AssignExpression* assign = (AssignExpression*)node;

            /* Hot-loop fusion: `IDENT = (IDENT|INT) OP (IDENT|INT)` with OP
             * in + - * / %. Operands are read through the interned-name
             * scope walk as borrowed references and the arithmetic runs on
             * raw int64 — no operand shells, no dispatch through
             * eval_expression/eval_infix. Any deviation (undefined name,
             * non-int operand, division by zero, int64 overflow promotion)
             * falls back to the generic evaluation below, which re-runs the
             * same pure expression with identical semantics. */
            if (assign->left->type == NODE_IDENTIFIER && assign->value->type == NODE_INFIX) {
                InfixExpression* fx = (InfixExpression*)assign->value;
                MZTokenType fop = fx->base.token->type;
                if (fop == TOKEN_PLUS || fop == TOKEN_MINUS || fop == TOKEN_ASTERISK ||
                    fop == TOKEN_SLASH || fop == TOKEN_MODULO) {
                    ASTNode* ln = fx->left;
                    ASTNode* rn = fx->right;
                    if ((ln->type == NODE_IDENTIFIER || ln->type == NODE_INTEGER) &&
                        (rn->type == NODE_IDENTIFIER || rn->type == NODE_INTEGER)) {
                        long long a = 0, b = 0;
                        int have = 1;
                        if (ln->type == NODE_INTEGER) {
                            a = ((IntegerLiteral*)ln)->value;
                        } else {
                            Object* lo = env_get(interp->env, ln->token->literal);
                            if (!lo || lo->type != OBJ_INT) have = 0;
                            else a = lo->as.int_val;
                        }
                        if (have) {
                            if (rn->type == NODE_INTEGER) {
                                b = ((IntegerLiteral*)rn)->value;
                            } else {
                                Object* ro = env_get(interp->env, rn->token->literal);
                                if (!ro || ro->type != OBJ_INT) have = 0;
                                else b = ro->as.int_val;
                            }
                        }
                        if (have) {
                            long long s = 0;
                            int promote = 0;
                            switch (fop) {
                                case TOKEN_PLUS:
                                    promote = __builtin_add_overflow(a, b, &s);
                                    break;
                                case TOKEN_MINUS:
                                    promote = __builtin_sub_overflow(a, b, &s);
                                    break;
                                case TOKEN_ASTERISK:
                                    promote = __builtin_mul_overflow(a, b, &s);
                                    break;
                                case TOKEN_SLASH:
                                    if (b == 0 || (b == -1 && a == (-0x7fffffffffffffffLL - 1))) {
                                        promote = 1;  /* RUNTIME002 / float promotion: generic path */
                                    } else {
                                        s = a / b;
                                    }
                                    break;
                                case TOKEN_MODULO:
                                    if (b == 0 || (b == -1 && a == (-0x7fffffffffffffffLL - 1))) {
                                        promote = 1;
                                    } else {
                                        s = a % b;
                                    }
                                    break;
                                default:
                                    break;
                            }
                            if (!promote) {
                                Identifier* fast_ident = (Identifier*)assign->left;
                                env_assign(interp->env, fast_ident->base.token->literal,
                                           object_int_new(s));
                                return object_null_new();
                            }
                            /* promote: fall through to the generic path */
                        }
                    }
                }
            }

            Object* value = eval_expression(interp, assign->value);
            if (value->type == OBJ_ERROR) return value;
            
            if (assign->left->type != NODE_IDENTIFIER &&
                assign->left->type != NODE_INDEX &&
                assign->left->type != NODE_METHOD_CALL) {
                safe_free(value);
                return object_error_new("Invalid assignment target");
            }

            if (assign->left->type != NODE_IDENTIFIER) {
                /* Container assignment: a[i] = v, m["k"] = v, m.k = v.
                 * The evaluated value's reference is transferred into the slot. */
                Object* err = NULL;
                Object** slot = resolve_value_slot(interp, assign->left, &err);
                if (!slot) { safe_free(value); return err ? err : object_error_new("Invalid assignment target"); }
                Object* old = *slot;
                *slot = value;
                if (old) object_free(old);
                return object_null_new();
            }

            Identifier* ident = (Identifier*)assign->left;
            /* `name = value` creates/updates a variable. env_assign scopes it
             * to the current frame so function locals stay isolated from the
             * caller (and blocks, which share the frame, update in place). */
            env_assign(interp->env, ident->base.token->literal, value);
            /* Statement results are discarded by eval_block — hand back the
             * null singleton instead of cloning the value. */
            return object_null_new();
        }
        
        case NODE_COMPOUND_ASSIGN: {
            CompoundAssignExpression* ca = (CompoundAssignExpression*)node;
            if (ca->target->type != NODE_IDENTIFIER &&
                ca->target->type != NODE_INDEX &&
                ca->target->type != NODE_METHOD_CALL) {
                return object_error_new("Invalid compound assignment target");
            }

            /* Container target: a[i] += v, m.k *= v */
            if (ca->target->type != NODE_IDENTIFIER) {
                Object* err = NULL;
                Object** slot = resolve_value_slot(interp, ca->target, &err);
                if (!slot) return err ? err : object_error_new("Invalid compound assignment target");
                Object* old_val = *slot;
                Object* rhs = eval_expression(interp, ca->value);
                if (rhs->type == OBJ_ERROR) return rhs;
                Object* result = NULL;
                MZTokenType op = ca->op;
                if (old_val->type == OBJ_INT && rhs->type == OBJ_INT) {
                    long long a = old_val->as.int_val, b = rhs->as.int_val, r = 0;
                    int ov = 0;
                    if (op == TOKEN_PLUS_ASSIGN) {
                        ov = __builtin_add_overflow(a, b, &r);
                        if (ov) return object_float_new((double)a + (double)b);
                    } else if (op == TOKEN_MINUS_ASSIGN) {
                        ov = __builtin_sub_overflow(a, b, &r);
                        if (ov) return object_float_new((double)a - (double)b);
                    } else if (op == TOKEN_ASTERISK_ASSIGN) {
                        ov = __builtin_mul_overflow(a, b, &r);
                        if (ov) return object_float_new((double)a * (double)b);
                    } else if (op == TOKEN_SLASH_ASSIGN) {
                        if (b == 0) return rt_error(interp, (ASTNode*)ca, "RUNTIME002", "Division by zero");
                        if (a == (-0x7fffffffffffffffLL - 1) && b == -1) return object_float_new(-(double)a);
                        r = a / b;
                    } else if (op == TOKEN_MODULO_ASSIGN) {
                        if (b == 0) return rt_error(interp, (ASTNode*)ca, "RUNTIME002", "Division by zero");
                        if (a == (-0x7fffffffffffffffLL - 1) && b == -1) return object_int_new(0);
                        r = a % b;
                    }
                    result = object_int_new(r);
                } else {
                    double a = (old_val->type == OBJ_INT) ? (double)old_val->as.int_val : old_val->as.float_val;
                    double b = (rhs->type == OBJ_INT) ? (double)rhs->as.int_val : rhs->as.float_val;
                    double r = 0;
                    if (op == TOKEN_PLUS_ASSIGN) r = a + b;
                    else if (op == TOKEN_MINUS_ASSIGN) r = a - b;
                    else if (op == TOKEN_ASTERISK_ASSIGN) r = a * b;
                    else if (op == TOKEN_SLASH_ASSIGN) r = a / b;
                    else if (op == TOKEN_MODULO_ASSIGN) r = (long long)a % (long long)b;
                    result = object_float_new(r);
                }
                safe_free(rhs);
                Object* old_obj = *slot;
                *slot = object_clone(result);
                if (old_obj) object_free(old_obj);
                return result;
            }

            Identifier* ident = (Identifier*)ca->target;
            /* Scope compound assignment to the current frame like plain
             * assignment, so `i += 1` inside a function updates the function's
             * local `i`, not a same-named caller variable. */
            Object* old_val = env_get_local(interp->env, ident->base.token->literal);
            if (!old_val) old_val = env_get(interp->env, ident->base.token->literal);
            if (!old_val) {
                return rt_error(interp, (ASTNode*)ca, "NAME001",
                        "Undefined variable in compound assignment");
            }
            Object* rhs = eval_expression(interp, ca->value);
            if (rhs->type == OBJ_ERROR) return rhs;
            
            /* Compute: old_val OP rhs */
            Object* result = NULL;
            MZTokenType op = ca->op;
            if (old_val->type == OBJ_INT && rhs->type == OBJ_INT) {
                /* 64-bit compound arithmetic with overflow promotion. */
                long long a = old_val->as.int_val;
                long long b = rhs->as.int_val;
                long long r = 0;
                int ov = 0;
                if (op == TOKEN_PLUS_ASSIGN) {
                    ov = __builtin_add_overflow(a, b, &r);
                    if (ov) return object_float_new((double)a + (double)b);
                } else if (op == TOKEN_MINUS_ASSIGN) {
                    ov = __builtin_sub_overflow(a, b, &r);
                    if (ov) return object_float_new((double)a - (double)b);
                } else if (op == TOKEN_ASTERISK_ASSIGN) {
                    ov = __builtin_mul_overflow(a, b, &r);
                    if (ov) return object_float_new((double)a * (double)b);
                } else if (op == TOKEN_SLASH_ASSIGN) {
                    if (b == 0) return rt_error(interp, (ASTNode*)ca, "RUNTIME002", "Division by zero");
                    if (a == (-0x7fffffffffffffffLL - 1) && b == -1) return object_float_new(-(double)a);
                    r = a / b;
                } else if (op == TOKEN_MODULO_ASSIGN) {
                    if (b == 0) return rt_error(interp, (ASTNode*)ca, "RUNTIME002", "Division by zero");
                    if (a == (-0x7fffffffffffffffLL - 1) && b == -1) return object_int_new(0);
                    r = a % b;
                }
                result = object_int_new(r);
            } else {
                double a = (old_val->type == OBJ_INT) ? (double)old_val->as.int_val : old_val->as.float_val;
                double b = (rhs->type == OBJ_INT) ? (double)rhs->as.int_val : rhs->as.float_val;
                double r = 0;
                if (op == TOKEN_PLUS_ASSIGN) r = a + b;
                else if (op == TOKEN_MINUS_ASSIGN) r = a - b;
                else if (op == TOKEN_ASTERISK_ASSIGN) r = a * b;
                else if (op == TOKEN_SLASH_ASSIGN) r = a / b;
                else if (op == TOKEN_MODULO_ASSIGN) r = (long long)a % (long long)b;
                result = object_float_new(r);
            }
            safe_free(rhs);
            env_assign(interp->env, ident->base.token->literal, result);
            return object_clone(result);
        }
        
        case NODE_METHOD_CALL: {
            MethodCallExpression* mc = (MethodCallExpression*)node;
            Object* obj = eval_expression(interp, mc->object);
            if (obj->type == OBJ_ERROR) return obj;

            /* Module method calls: alias.func(args) or alias.constant */
            if (obj->type == OBJ_MODULE) {
                Environment* menv = obj->as.module.env;
                Object* fn_obj = env_get(menv, mc->method);
                if (!fn_obj) {
                    char err[300];
                    snprintf(err, sizeof(err), "Module '%s' has no member '%s'",
                             obj->as.module.name, mc->method);
                    if (interp->diag)
                        mz_diag_emit_code(interp->diag, "NAME001", mc->base.token->line,
                                          mc->base.token->column, mc->base.token->line,
                                          mc->base.token->column + (int)strlen(obj->as.module.name) +
                                          (int)strlen(mc->method) + 1,
                                          "%s", err);
                    return object_error_new(err);
                }
                /* If the member is not a function, treat it as a constant access.
                 * If args were passed, that's an error; otherwise return the value. */
                if (fn_obj->type != OBJ_FUNCTION && fn_obj->type != OBJ_BUILTIN) {
                    if (mc->arg_count > 0) {
                        char err[300];
                        snprintf(err, sizeof(err), "'%s.%s' is not a function",
                                 obj->as.module.name, mc->method);
                        if (interp->diag)
                            mz_diag_emit_code(interp->diag, "RUNTIME007", mc->base.token->line,
                                              mc->base.token->column, mc->base.token->line,
                                              mc->base.token->column + (int)strlen(obj->as.module.name) +
                                              (int)strlen(mc->method) + 1,
                                              "%s", err);
                        return object_error_new(err);
                    }
                    return object_clone(fn_obj);
                }

                /* Package export visibility: modules that use `pub fn`
                 * export only their public functions. Reaching a private
                 * function through the module namespace is a PKG011 error. */
                if (fn_obj->type == OBJ_FUNCTION &&
                    !object_module_is_public(obj, mc->method)) {
                    char err[400];
                    snprintf(err, sizeof(err),
                             "Function '%s' is private to module '%s'",
                             mc->method, obj->as.module.name);
                    if (interp->diag)
                        mz_diag_emit_code(interp->diag, "PKG011", mc->base.token->line,
                                          mc->base.token->column, mc->base.token->line,
                                          mc->base.token->column + (int)strlen(obj->as.module.name) +
                                          (int)strlen(mc->method) + 1,
                                          "function '%s' is private to module '%s'",
                                          mc->method, obj->as.module.name);
                    if (interp->diag)
                        mz_diag_set_help(interp->diag,
                                         "declare it as 'pub fn %s' in the package "
                                         "source to export it across the package boundary",
                                         mc->method);
                    return object_error_new(err);
                }

                /* Evaluate the arguments */
                int arg_count = mc->arg_count;
                Object** args = NULL;
                if (arg_count > 0) {
                    args = static_cast<Object**>(malloc(sizeof(Object*) * arg_count));
                    ASTNode* arg = mc->arguments;
                    int i = 0;
                    while (arg && i < arg_count) {
                        Object* v = eval_expression(interp, arg);
                        if (v && v->type == OBJ_ERROR) {
                            for (int j = 0; j < i; j++) safe_free(args[j]);
                            free(args);
                            return v;
                        }
                        args[i++] = v;
                        arg = arg->next;
                    }
                }

                Object* result = NULL;

                if (fn_obj->type == OBJ_BUILTIN) {
                    /* Native module function: dispatch through the builtin */
                    BuiltinFn bfn = fn_obj->as.builtin.fn;
                    if (!bfn) {
                        for (int i = 0; i < builtin_count; i++) {
                            if (strcmp(builtins[i].name, fn_obj->as.builtin.name) == 0) {
                                bfn = builtins[i].fn;
                                break;
                            }
                        }
                    }
                    if (!bfn) {
                        result = rt_error(interp, (ASTNode*)mc, "NAME002",
                          "Unknown native module function");
                    } else {
                        Object* arg_array = object_array_new(arg_count);
                        Object** arr_elems = (Object**)arg_array->as.array.elements;
                        for (int i = 0; i < arg_count; i++) arr_elems[i] = args[i];
                        result = bfn(arg_array);
                        /* Release every argument reference (ref-counted). */
                        for (int i = 0; i < arg_count; i++) {
                            object_free(args[i]);
                        }
                        free(arg_array->as.array.elements);
                        free(arg_array);
                    }
                    free(args);
                    return result;
                }

                /* Call through the shared call path so module functions get
                 * the same semantics as every other call: reference-counted
                 * capture environments (closures returned from module fns
                 * stay valid), frame-local maps/arrays transferred by
                 * reference on return (builder APIs work), the shared arity
                 * model (RUNTIME010 on wrong counts; defaults/rest), and the
                 * call-site span for diagnostics. call_function_object
                 * consumes args (+1 each) and fn_obj is cloned internally. */
                Object* fn_clone = object_clone(fn_obj);  /* call path consumes it */
                result = call_function_object(interp, fn_clone, args, arg_count, (ASTNode*)mc);
                /* call_function_object freed args and its elements */
                return result;
            }

            /* Safe navigation "?.": a null receiver yields null. Ordinary
             * property-access errors are preserved for other types. */
            if (mc->safe_access && obj->type == OBJ_NULL) {
                object_free(obj);
                return object_null_new();
            }

            /* String methods */
            if (obj->type == OBJ_STRING) {
                /* Aliases normalize to the canonical implementation so
                 * behavior (and error messages) stay identical. */
                const char* method_name = mc->method;
                if (strcmp(method_name, "to_lower") == 0 ||
                    strcmp(method_name, "to_lowercase") == 0) {
                    method_name = "lower";
                } else if (strcmp(method_name, "to_upper") == 0 ||
                           strcmp(method_name, "to_uppercase") == 0) {
                    method_name = "upper";
                } else if (strcmp(method_name, "length") == 0) {
                    method_name = "len";
                }
                const char* str = obj->as.string_val;
                int slen = strlen(str);
                Object* result = NULL;
                
                if (strcmp(method_name, "upper") == 0) {
                    char* buf = static_cast<char*>(malloc(slen + 1));
                    for (int i = 0; i < slen; i++) buf[i] = toupper(str[i]);
                    buf[slen] = 0;
                    result = object_string_new(buf);
                    free(buf);
                } else if (strcmp(method_name, "lower") == 0) {
                    char* buf = static_cast<char*>(malloc(slen + 1));
                    for (int i = 0; i < slen; i++) buf[i] = tolower(str[i]);
                    buf[slen] = 0;
                    result = object_string_new(buf);
                    free(buf);
                } else if (strcmp(method_name, "len") == 0) {
                    result = object_int_new(slen);
                } else if (strcmp(method_name, "trim") == 0) {
                    int start = 0, end = slen - 1;
                    while (start <= end && isspace(str[start])) start++;
                    while (end >= start && isspace(str[end])) end--;
                    int newlen = end - start + 1;
                    char* buf = static_cast<char*>(malloc(newlen + 1));
                    memcpy(buf, str + start, newlen);
                    buf[newlen] = 0;
                    result = object_string_new(buf);
                    free(buf);
                } else if (strcmp(method_name, "reverse") == 0) {
                    char* buf = static_cast<char*>(malloc(slen + 1));
                    for (int i = 0; i < slen; i++) buf[i] = str[slen - 1 - i];
                    buf[slen] = 0;
                    result = object_string_new(buf);
                    free(buf);
                } else if (strcmp(method_name, "contains") == 0 && mc->arg_count >= 1) {
                    ASTNode* arg = mc->arguments;
                    Object* arg_val = eval_expression(interp, arg);
                    if (arg_val->type == OBJ_STRING) {
                        result = object_boolean_new(strstr(str, arg_val->as.string_val) != NULL);
                    } else {
                        result = object_boolean_new(0);
                    }
                    safe_free(arg_val);
                } else if (strcmp(method_name, "starts_with") == 0 && mc->arg_count >= 1) {
                    ASTNode* arg = mc->arguments;
                    Object* arg_val = eval_expression(interp, arg);
                    if (arg_val->type == OBJ_STRING) {
                        int plen = strlen(arg_val->as.string_val);
                        result = object_boolean_new(slen >= plen && strncmp(str, arg_val->as.string_val, plen) == 0);
                    } else {
                        result = object_boolean_new(0);
                    }
                    safe_free(arg_val);
                } else if (strcmp(method_name, "ends_with") == 0 && mc->arg_count >= 1) {
                    ASTNode* arg = mc->arguments;
                    Object* arg_val = eval_expression(interp, arg);
                    if (arg_val->type == OBJ_STRING) {
                        int slen2 = strlen(arg_val->as.string_val);
                        result = object_boolean_new(slen >= slen2 && strcmp(str + slen - slen2, arg_val->as.string_val) == 0);
                    } else {
                        result = object_boolean_new(0);
                    }
                    safe_free(arg_val);
                } else if (strcmp(method_name, "replace") == 0 && mc->arg_count >= 2) {
                    ASTNode* arg1 = mc->arguments;
                    Object* old_val = eval_expression(interp, arg1);
                    ASTNode* arg2 = arg1->next;
                    Object* new_val = eval_expression(interp, arg2);
                    if (old_val->type == OBJ_STRING && new_val->type == OBJ_STRING) {
                        /* Simple replace (not in-place, replaces all) */
                        char* old_str = old_val->as.string_val;
                        char* new_str = new_val->as.string_val;
                        int old_len = strlen(old_str);
                        int new_len = strlen(new_str);
                        /* Count occurrences */
                        int count = 0;
                        const char* p = str;
                        while ((p = strstr(p, old_str)) != NULL) { count++; p += old_len; }
                        /* Build result */
                        int result_len = slen + count * (new_len - old_len);
                        char* buf = static_cast<char*>(malloc(result_len + 1));
                        int bi = 0;
                        p = str;
                        const char* prev = str;
                        while ((p = strstr(p, old_str)) != NULL) {
                            memcpy(buf + bi, prev, p - prev);
                            bi += p - prev;
                            memcpy(buf + bi, new_str, new_len);
                            bi += new_len;
                            p += old_len;
                            prev = p;
                        }
                        strcpy(buf + bi, prev);
                        result = object_string_new(buf);
                        free(buf);
                    } else {
                        result = object_error_new("replace requires string arguments");
                    }
                    safe_free(old_val);
                    safe_free(new_val);
                } else if (strcmp(method_name, "split") == 0 && mc->arg_count >= 1) {
                    ASTNode* arg = mc->arguments;
                    Object* sep_val = eval_expression(interp, arg);
                    if (sep_val->type == OBJ_STRING) {
                        char* sep = sep_val->as.string_val;
                        int sep_len = strlen(sep);
                        if (sep_len == 0) {
                            /* Split into characters */
                            Object* arr = object_array_new(slen);
                            Object** elems = (Object**)arr->as.array.elements;
                            for (int i = 0; i < slen; i++) {
                                char buf[2] = { str[i], 0 };
                                elems[i] = object_string_new(buf);
                            }
                            result = arr;
                        } else {
                            /* Split by separator */
                            int count = 1;
                            const char* p = str;
                            while ((p = strstr(p, sep)) != NULL) { count++; p += sep_len; }
                            Object* arr = object_array_new(count);
                            Object** elems = (Object**)arr->as.array.elements;
                            int idx2 = 0;
                            const char* prev = str;
                            p = str;
                            while ((p = strstr(p, sep)) != NULL) {
                                int part_len = p - prev;
                                char* buf = static_cast<char*>(malloc(part_len + 1));
                                memcpy(buf, prev, part_len);
                                buf[part_len] = 0;
                                elems[idx2++] = object_string_new(buf);
                                free(buf);
                                p += sep_len;
                                prev = p;
                            }
                            int part_len = strlen(prev);
                            char* buf = static_cast<char*>(malloc(part_len + 1));
                            memcpy(buf, prev, part_len);
                            buf[part_len] = 0;
                            elems[idx2++] = object_string_new(buf);
                            free(buf);
                            result = arr;
                        }
                    } else {
                        result = object_error_new("split requires string separator");
                    }
                    safe_free(sep_val);
                }
                
                if (result) {
                    safe_free(obj);
                    return result;
                }
                /* Fall through to builtin method call if no string method matched */
            }
            
            /* Native objects (server handles, request/response, db connections) */
            if (obj->type == OBJ_NATIVE) {
                const NativeDef* ndef = obj->as.native.def;
                if (!ndef || !ndef->methods) {
                    return object_error_new("Native object has no methods");
                }
                const NativeMethod* nm = NULL;
                for (int i = 0; i < ndef->method_count; i++) {
                    if (strcmp(ndef->methods[i].name, mc->method) == 0) {
                        nm = &ndef->methods[i];
                        break;
                    }
                }
                if (!nm) {
                    char err[300];
                    snprintf(err, sizeof(err), "Native %s has no method '%s'",
                             ndef->kind ? ndef->kind : "object", mc->method);
                    return object_error_new(err);
                }
                Object** args = static_cast<Object**>(malloc(sizeof(Object*) * (mc->arg_count + 1)));
                args[0] = obj;
                int arg_count = 1;
                ASTNode* arg_expr = mc->arguments;
                for (int i = 0; i < mc->arg_count; i++) {
                    args[arg_count++] = eval_expression(interp, arg_expr);
                    arg_expr = arg_expr->next;
                }
                Object* arg_array = object_array_new(arg_count);
                Object** arr_elems = (Object**)arg_array->as.array.elements;
                for (int i = 0; i < arg_count; i++) arr_elems[i] = args[i];

                Object* result = nm->fn(arg_array);

                /* Release every argument reference (ref-counted), including
                 * the native self object's shell — unless the method returned
                 * self itself (chainable calls like res.status(404)), in
                 * which case self's reference becomes the result's. */
                for (int i = 0; i < arg_count; i++) {
                    if (args[i] != result) object_free(args[i]);
                }
                free(arg_array->as.array.elements);
                free(arg_array);
                free(args);
                return result;
            }

            /* Map property access and methods */
            if (obj->type == OBJ_MAP) {
                Object* result = NULL;
                int is_method = mc->arg_count > 0 ||
                                strcmp(mc->method, "len") == 0 ||
                                strcmp(mc->method, "keys") == 0 ||
                                strcmp(mc->method, "values") == 0;
                if (!is_method && mc->arg_count == 0) {
                    /* Property read: missing keys yield null (safe read) */
                    Object* val = map_get(obj, mc->method);
                    if (!val) {
                        result = object_null_new();
                    } else if (val->type == OBJ_ARRAY || val->type == OBJ_MAP) {
                        val->ref_count++;  /* reference types stay shared */
                        result = val;
                    } else {
                        result = object_clone(val);
                    }
                    return result;
                }
                if (strcmp(mc->method, "keys") == 0) {
                    result = object_array_new(obj->as.map.count);
                    Object** elems = (Object**)result->as.array.elements;
                    for (int i = 0; i < obj->as.map.count; i++) {
                        elems[i] = object_string_new(obj->as.map.keys[i]);
                    }
                } else if (strcmp(mc->method, "values") == 0) {
                    result = object_array_new(obj->as.map.count);
                    Object** elems = (Object**)result->as.array.elements;
                    for (int i = 0; i < obj->as.map.count; i++) {
                        elems[i] = object_clone(obj->as.map.values[i]);
                    }
                } else if (strcmp(mc->method, "has") == 0 && mc->arg_count >= 1) {
                    ASTNode* arg = mc->arguments;
                    Object* key_val = eval_expression(interp, arg);
                    if (key_val->type == OBJ_STRING) {
                        result = object_boolean_new(map_has(obj, key_val->as.string_val));
                    } else {
                        result = object_error_new("has: key must be a string");
                    }
                    safe_free(key_val);
                } else if (strcmp(mc->method, "delete") == 0 && mc->arg_count >= 1) {
                    ASTNode* arg = mc->arguments;
                    Object* key_val = eval_expression(interp, arg);
                    if (key_val->type == OBJ_STRING) {
                        result = object_boolean_new(map_delete(obj, key_val->as.string_val));
                    } else {
                        result = object_error_new("delete: key must be a string");
                    }
                    safe_free(key_val);
                } else if (strcmp(mc->method, "len") == 0) {
                    result = object_int_new(obj->as.map.count);
                } else if (strcmp(mc->method, "set") == 0 && mc->arg_count >= 2) {
                    ASTNode* arg = mc->arguments;
                    Object* key_val = eval_expression(interp, arg);
                    Object* val_val = eval_expression(interp, arg->next);
                    if (key_val->type == OBJ_STRING) {
                        map_set(obj, key_val->as.string_val, object_clone(val_val));
                        result = object_null_new();
                    } else {
                        result = object_error_new("set: key must be a string");
                    }
                    safe_free(key_val);
                    safe_free(val_val);
                }
                if (result) return result;
                return object_error_new("Unknown map method");
            }

            /* Array methods */
            if (obj->type == OBJ_ARRAY) {
                Object* result = NULL;
                
                if (strcmp(mc->method, "len") == 0) {
                    result = object_int_new(obj->as.array.count);
                } else if (strcmp(mc->method, "push") == 0 && mc->arg_count >= 1) {
                    /* push modifies the array in place */
                    ASTNode* arg = mc->arguments;
                    Object* val = eval_expression(interp, arg);
                    Object** elems = (Object**)obj->as.array.elements;
                    int new_count = obj->as.array.count + 1;
                    elems = static_cast<Object**>(realloc(elems, sizeof(Object*) * new_count));
                    elems[new_count - 1] = object_clone(val);
                    obj->as.array.elements = elems;
                    obj->as.array.count = new_count;
                    safe_free(val);
                    result = object_null_new();
                } else if (strcmp(mc->method, "pop") == 0) {
                    if (obj->as.array.count == 0) {
                        result = object_null_new();
                    } else {
                        Object** elems = (Object**)obj->as.array.elements;
                        result = elems[obj->as.array.count - 1];
                        obj->as.array.count--;
                    }
                } else if (strcmp(mc->method, "reverse") == 0) {
                    int n = obj->as.array.count;
                    Object** elems = (Object**)obj->as.array.elements;
                    Object* arr = object_array_new(n);
                    Object** new_elems = (Object**)arr->as.array.elements;
                    for (int i = 0; i < n; i++) {
                        new_elems[i] = object_clone(elems[n - 1 - i]);
                    }
                    result = arr;
                }
                
                if (result) {
                    safe_free(obj);
                    return result;
                }
            }
            
            /* Fall through to generic builtin method call */
            Object** args = static_cast<Object**>(malloc(sizeof(Object*) * (mc->arg_count + 1)));
            args[0] = obj;
            int arg_count = 1;
            ASTNode* arg_expr = mc->arguments;
            for (int i = 0; i < mc->arg_count; i++) {
                args[arg_count] = eval_expression(interp, arg_expr);
                arg_count++;
                arg_expr = arg_expr->next;
            }
            
            Object* arg_array = object_array_new(arg_count);
            Object** arr_elems = (Object**)arg_array->as.array.elements;
            for (int i = 0; i < arg_count; i++) {
                arr_elems[i] = args[i];
            }
            
            BuiltinFn fn = NULL;
            for (int i = 0; i < builtin_count; i++) {
                if (strcmp(builtins[i].name, mc->method) == 0) {
                    fn = builtins[i].fn;
                    break;
                }
            }
            
            Object* result;
            if (fn) {
                result = fn(arg_array);
            } else {
                result = rt_error(interp, (ASTNode*)mc, "RUNTIME004",
                                  "Unknown method '%s' on %s",
                                  mc->method, object_type_name(obj->type));
                if (interp->diag &&
                    (strcmp(mc->method, "bxor") == 0 || strcmp(mc->method, "band") == 0 ||
                     strcmp(mc->method, "bor") == 0 || strcmp(mc->method, "bnot") == 0 ||
                     strcmp(mc->method, "shl") == 0 || strcmp(mc->method, "shr") == 0))
                    mz_diag_set_help(interp->diag,
                                     "Mozhi has no bitwise methods or operators; "
                                     "use arithmetic operators ('**' for exponentiation)");
            }
            
            Object** aelems = (Object**)arg_array->as.array.elements;
            for (int i = 0; i < arg_array->as.array.count; i++) {
                if (!is_ref_type(aelems[i]->type)) {
                    object_free(aelems[i]);
                }
            }
            free(arg_array->as.array.elements);
            free(arg_array);
            free(args);
            return result;
        }
        
        case NODE_IMPORT:
            /* Imports are no-ops for now (module system not yet implemented) */
            return object_null_new();
        
        case NODE_STRUCT:
        case NODE_ENUM:
        case NODE_TRAIT:
        case NODE_IMPL:
        case NODE_TRY:
        case NODE_DEFER:
            /* These are parsed but not yet evaluated — return null */
            return object_null_new();
        
        default:
            return object_error_new("Unknown expression type");
    }
}
