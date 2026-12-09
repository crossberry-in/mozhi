#ifndef AST_H
#define AST_H

#ifdef __cplusplus
extern "C" {
#endif

#include "token.h"
#include <stdlib.h>
#include <string.h>

typedef enum {
    NODE_PROGRAM,
    NODE_IDENTIFIER,
    NODE_INTEGER,
    NODE_FLOAT,
    NODE_STRING,
    NODE_INTERPOLATED,
    NODE_BOOLEAN,
    NODE_NULL,
    NODE_PREFIX,
    NODE_INFIX,
    NODE_ASSIGN,
    NODE_COMPOUND_ASSIGN, /* +=, -=, *=, /=, %= */
    NODE_BLOCK,
    NODE_IF,
    NODE_WHILE,
    NODE_FOR,
    NODE_FOR_IN,
    NODE_FUNCTION,
    NODE_FUNC,
    NODE_CALL,
    NODE_ARRAY,
    NODE_INDEX,
    NODE_RETURN,
    NODE_BREAK,
    NODE_CONTINUE,
    NODE_CONST,
    NODE_EXPRESSION,
    NODE_MATCH,
    NODE_CASE,
    NODE_IMPORT,
    NODE_MAP,        /* { key: value, ... } object/map literal */
    NODE_STRUCT,
    NODE_ENUM,
    NODE_TRAIT,
    NODE_IMPL,
    NODE_TRY,
    NODE_DEFER,
    NODE_POWER,
    NODE_METHOD_CALL, /* obj.method(args) */
} NodeType;

typedef struct ASTNode {
    NodeType type;
    Token* token;
    struct ASTNode* next;
} ASTNode;

typedef struct {
    ASTNode base;
    ASTNode* statements;
} Program;

typedef struct {
    ASTNode base;
} Identifier;

typedef struct {
    ASTNode base;
    long long value;
} IntegerLiteral;

typedef struct {
    ASTNode base;
    double value;
} FloatLiteral;

typedef struct {
    ASTNode base;
    char* value;
} StringLiteral;

typedef struct {
    ASTNode base;
    char* value;
    ASTNode* expressions;
} InterpolatedString;

typedef struct {
    ASTNode base;
    int value;
} BooleanLiteral;

typedef struct {
    ASTNode base;
    ASTNode* condition;
    ASTNode* consequence;
    ASTNode* alternative;
} IfExpression;

typedef struct {
    ASTNode base;
    ASTNode* condition;
    ASTNode* body;
} WhileExpression;

typedef struct {
    ASTNode base;
    ASTNode* initializer;
    ASTNode* condition;
    ASTNode* increment;
    ASTNode* body;
} ForExpression;

typedef struct {
    ASTNode base;
    char* variable;
    ASTNode* iterable;
    ASTNode* body;
} ForInExpression;

typedef struct {
    ASTNode base;
    ASTNode* parameters;
    ASTNode* body;
    char* name;         /* declared name; NULL for anonymous fn expressions */
    char** param_names;
    int param_count;
    /* Parameter default expressions, parallel to param_names.
     * NULL entry (or NULL array) = required parameter. Owned by the
     * parse-time node; eval-time FunctionLiterals share the decl's array
     * (same lifetime pattern as param_names). */
    ASTNode** param_defaults;
    /* "...name" rest parameter; NULL when the function has none.
     * Always the LAST parameter when present. */
    char* rest_param_name;
    /* Declared with `pub fn` (public across module boundaries).
     * Package modules that use `pub` anywhere expose only their
     * public functions to importers (PKG011 otherwise). */
    int is_public;
} FunctionLiteral;

typedef struct {
    ASTNode base;
    char* name;
    char** param_names;
    int param_count;
    ASTNode** param_defaults;   /* parallel defaults, see FunctionLiteral */
    char* rest_param_name;      /* "...name" or NULL */
    ASTNode* body;
    /* Set when the declaration was written `pub fn` (see FunctionLiteral). */
    int is_public;
} FuncDeclaration;

typedef struct {
    ASTNode base;
    ASTNode* function;
    ASTNode* arguments;
    int arg_count;
} CallExpression;

typedef struct {
    ASTNode base;
    ASTNode* left;
    ASTNode* right;
} InfixExpression;

typedef struct {
    ASTNode base;
    ASTNode* operand;
} PrefixExpression;

typedef struct {
    ASTNode base;
    ASTNode* elements;
    int count;
} ArrayLiteral;

typedef struct {
    ASTNode base;
    ASTNode* left;
    ASTNode* index;
} IndexExpression;

typedef struct {
    ASTNode base;
    char* name;
    ASTNode* value;
} ConstStatement;

typedef struct {
    ASTNode base;
    ASTNode* value;
} ReturnStatement;

typedef struct {
    ASTNode base;
    ASTNode* statements;
    int count;
} BlockStatement;

typedef struct {
    ASTNode base;
    ASTNode* expression;
} ExpressionStatement;

typedef struct {
    ASTNode base;
    ASTNode* left;
    ASTNode* value;
} AssignExpression;

typedef struct {
    ASTNode base;
    ASTNode* target;     /* the identifier being modified */
    MZTokenType op;        /* TOKEN_PLUS_ASSIGN, TOKEN_MINUS_ASSIGN, etc. */
    ASTNode* value;      /* the value to add/subtract/etc. */
} CompoundAssignExpression;

typedef struct {
    ASTNode base;
    ASTNode* value;
    ASTNode* cases;
    ASTNode* default_case;
} MatchExpression;

typedef struct {
    ASTNode base;
    ASTNode* pattern;
    ASTNode* body;
} CaseClause;

typedef struct {
    ASTNode base;
    char* module_name;
    ASTNode* sub_modules;  /* for import std.io (list of sub-module names) */
    /* Foreign-language import: `import python "mod.py" as alias`.
     * import_lang is NULL for classic Mozhi imports; when set it names a
     * language frontend (see docs/UNIVERSAL_IMPORT.md) and import_path is
     * the source file converted at load time. import_alias is the binding
     * name (always set for language imports). */
    char* import_lang;
    char* import_path;
    char* import_alias;
    /* Selective import: `from math import add, multiply`.
     * select_names lists the symbols to bind; NULL when the import is
     * not selective. */
    char** select_names;
    int select_count;
} ImportStatement;

typedef struct {
    ASTNode base;
    ASTNode* keys;    /* linked list of key nodes (IDENT literal or STRING), count long */
    ASTNode* values;  /* linked list of value nodes, count long */
    int count;
} MapLiteral;

typedef struct {
    ASTNode base;
    char* name;
    ASTNode* fields;  /* list of field declarations (name + type) */
} StructDeclaration;

typedef struct {
    ASTNode base;
    char* name;
    ASTNode* variants;  /* list of variant names */
} EnumDeclaration;

typedef struct {
    ASTNode base;
    char* name;
    ASTNode* methods;  /* method signatures */
} TraitDeclaration;

typedef struct {
    ASTNode base;
    char* trait_name;
    char* type_name;
    ASTNode* methods;  /* method implementations */
} ImplDeclaration;

typedef struct {
    ASTNode base;
    ASTNode* try_body;
    ASTNode* catch_body;
    char* error_var;
} TryCatchExpression;

typedef struct {
    ASTNode base;
    ASTNode* body;
} DeferStatement;

typedef struct {
    ASTNode base;
    ASTNode* left;
    ASTNode* right;
} PowerExpression;

typedef struct {
    ASTNode base;
    ASTNode* object;    /* the object being called on */
    char* method;       /* method name */
    ASTNode* arguments; /* arguments list */
    int arg_count;
    int safe_access;    /* parsed with "?.": null receiver yields null */
} MethodCallExpression;

ASTNode* ast_node_new(NodeType type, Token* token);
void ast_node_free(ASTNode* node);
const char* ast_node_type_name(NodeType type);

#ifdef __cplusplus
}
#endif

#endif
