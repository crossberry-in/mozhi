// prod_dump — production oracle: lexes+parses a .mz file with the C++
// production lexer/parser and dumps a stable text form for differential
// testing against the Mozhi self-host frontend (selfhost/frontend).
// NOT part of the repository; a local testing oracle only.
#include "lexer.h"
#include "token.h"
#include "parser.h"
#include "ast.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static const char* tok_type_name(MZTokenType t) {
    return token_type_name(t);
}

static void dump_tokens(const char* src) {
    Lexer* lx = lexer_new(src);
    Token* tok;
    while ((tok = lexer_next_token(lx)) != NULL) {
        if (tok->type == TOKEN_EOF) { printf("EOF - %d %d\n", tok->line, tok->column); token_free(tok); break; }
        printf("%s %s %d %d\n", tok_type_name(tok->type),
               tok->literal ? tok->literal : "-", tok->line, tok->column);
        token_free(tok);
    }
    lexer_free(lx);
}

static void dump_fn_node(FuncDeclaration* f) {
    int defaults = 0;
    if (f->param_defaults) {
        for (int i = 0; i < f->param_count; i++) {
            if (f->param_defaults[i]) defaults++;
        }
    }
    printf("FUNC %s params=%d rest=%s defaults=%d pub=%d line=%d\n",
           f->name ? f->name : "-",
           f->param_count,
           f->rest_param_name ? f->rest_param_name : "-",
           defaults,
           f->is_public,
           f->base.token ? f->base.token->line : 0);
}

static void walk_statement(ASTNode* node, int depth) {
    if (!node) return;
    if (node->type == NODE_FUNC) {
        dump_fn_node((FuncDeclaration*)node);
    } else if (node->type == NODE_CONST) {
        ConstStatement* c = (ConstStatement*)node;
        printf("CONST %s line=%d\n", c->name ? c->name : "-", c->base.token ? c->base.token->line : 0);
    } else if (node->type == NODE_IMPORT) {
        ImportStatement* im = (ImportStatement*)node;
        printf("IMPORT %s line=%d\n", im->module_name ? im->module_name : "-",
               node->token ? node->token->line : 0);
    } else if (node->type == NODE_EXPRESSION) {
        printf("EXPR line=%d\n", node->token ? node->token->line : 0);
    } else {
        printf("STMT %s line=%d\n", ast_node_type_name(node->type),
               node->token ? node->token->line : 0);
    }
    if (depth < 1) {
        // do not recurse at top level; inventory only
    }
}

int main(int argc, char** argv) {
    if (argc < 2) { fprintf(stderr, "usage: prod_dump <file.mz> [--tokens]\n"); return 2; }
    FILE* fp = fopen(argv[1], "rb");
    if (!fp) { fprintf(stderr, "cannot open %s\n", argv[1]); return 2; }
    fseek(fp, 0, SEEK_END);
    long n = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    char* src = (char*)malloc(n + 1);
    if (fread(src, 1, n, fp) != (size_t)n) { fprintf(stderr, "read failed\n"); return 2; }
    src[n] = 0;
    fclose(fp);

    if (argc > 2 && strcmp(argv[2], "--tokens") == 0) {
        dump_tokens(src);
        free(src);
        return 0;
    }

    Lexer* lx = lexer_new(src);
    Parser* ps = parser_new(lx);
    parser_set_diagnostics(ps, NULL);
    Program* prog = parser_parse_program(ps);
    printf("ERRORS %d\n", ps->error_count);
    for (int i = 0; i < ps->error_count; i++) {
        printf("ERRMSG %s\n", ps->errors[i]);
    }
    ASTNode* s = prog->statements;
    int count = 0;
    while (s) { walk_statement(s, 0); count++; s = s->next; }
    printf("STMTS %d\n", count);
    parser_free(ps);
    lexer_free(lx);
    free(src);
    return 0;
}
