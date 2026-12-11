#define _POSIX_C_SOURCE 200809L
#include "parser.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <ctype.h>

/* Forward declarations */
static ASTNode* parser_parse_expression(Parser* parser, Precedence prec);
static ASTNode* parser_parse_statement(Parser* parser);
static ASTNode* parser_parse_block(Parser* parser);

/* --- Diagnostics helpers --- */

/* Human description of a token for "found X" messages.
 * Writes into buf; returns buf. */
static const char* token_describe(Token* tok, char* buf, size_t buflen) {
    if (!tok) { snprintf(buf, buflen, "end of input"); return buf; }
    switch (tok->type) {
        case TOKEN_EOF:      snprintf(buf, buflen, "end of input"); return buf;
        case TOKEN_ILLEGAL:  snprintf(buf, buflen, "illegal character '%s'", tok->literal); return buf;
        case TOKEN_STRING:   snprintf(buf, buflen, "string literal"); return buf;
        case TOKEN_INT:      snprintf(buf, buflen, "number '%s'", tok->literal); return buf;
        case TOKEN_FLOAT:    snprintf(buf, buflen, "number '%s'", tok->literal); return buf;
        case TOKEN_IDENT:    snprintf(buf, buflen, "identifier '%s'", tok->literal); return buf;
        default:
            if (tok->literal && tok->literal[0])
                snprintf(buf, buflen, "'%s'", tok->literal);
            else
                snprintf(buf, buflen, "%s", token_type_name(tok->type));
            return buf;
    }
}

/* End column (inclusive) of a token, given its start column. */
static int token_end_column(Token* tok) {
    if (!tok || tok->column <= 0) return 0;
    int len = tok->literal ? (int)strlen(tok->literal) : 1;
    if (len < 1) len = 1;
    return tok->column + len - 1;
}

/* Advice for characters that exist in other languages but not Mozhi. */
static const char* illegal_char_hint(char c) {
    switch (c) {
        case '^': return "exponentiation is written with '**' in Mozhi, e.g. 5 ** 3";
        case '|': return "logical OR is the keyword 'or' in Mozhi (there is no '|' operator)";
        case '&': return "logical AND is the keyword 'and' in Mozhi (there is no '&' operator)";
        case '~': return "logical NOT is the '!' operator in Mozhi";
        case '\'': return "single quotes do not delimit strings; use double quotes \"...\"";
        case '?': return "'?' is only used in '?.' (safe property access) and '?\?' (null coalescing) in Mozhi";
        case '$': case '@': case '`': case ';': case ':': return NULL;
        default: return NULL;
    }
}

/* Report an illegal-character token as LEX001 and remember the char. */
static void parser_report_illegal(Parser* parser, Token* tok) {
    if (!parser->diag || !tok || tok->type != TOKEN_ILLEGAL) return;
    char c = tok->literal ? tok->literal[0] : '?';
    if (isprint((unsigned char)c) && (unsigned char)c < 0x80) {
        mz_diag_emit_code(parser->diag, "LEX001", tok->line, tok->column,
                          tok->line, token_end_column(tok),
                          "the character '%c' is not part of the Mozhi language", c);
        const char* hint = illegal_char_hint(c);
        if (hint) mz_diag_set_help(parser->diag, "%s", hint);
    } else {
        /* non-ASCII byte (e.g. inside an identifier): name the byte */
        mz_diag_emit_code(parser->diag, "LEX001", tok->line, tok->column,
                          tok->line, token_end_column(tok),
                          "byte 0x%02X is not valid here — Mozhi identifiers and "
                          "operators use ASCII characters", (unsigned char)c);
        mz_diag_set_help(parser->diag,
                         "rewrite the name using ASCII letters, digits and '_'");
    }
}

void parser_set_diagnostics(Parser* parser, MZDiagnostics* diag) {
    if (!parser) return;
    parser->diag = diag;
    if (parser->lexer) lexer_set_diagnostics(parser->lexer, diag);
}

/* Maintain the open-delimiter stack while advancing tokens. */
static void parser_track_delims(Parser* parser, Token* tok) {
    if (!tok) return;
    char c = 0;
    if (tok->type == TOKEN_LPAREN) c = '(';
    else if (tok->type == TOKEN_LBRACE) c = '{';
    else if (tok->type == TOKEN_LBRACKET) c = '[';
    if (c) {
        if (parser->open_count < MZ_MAX_OPEN_DELIMS) {
            parser->open[parser->open_count].line = tok->line;
            parser->open[parser->open_count].col = tok->column;
            parser->open[parser->open_count].ch = c;
            parser->open_count++;
        }
        return;
    }
    char close = 0;
    if (tok->type == TOKEN_RPAREN) close = '(';
    else if (tok->type == TOKEN_RBRACE) close = '{';
    else if (tok->type == TOKEN_RBRACKET) close = '[';
    if (close && parser->open_count > 0) {
        /* pop innermost matching opener (tolerate mismatched nesting) */
        for (int i = parser->open_count - 1; i >= 0; i--) {
            if (parser->open[i].ch == close) {
                parser->open_count = i;
                return;
            }
        }
    }
}

/* --- Parser helpers --- */

static void parser_next_token(Parser* parser) {
    /* Don't free cur_token — AST nodes hold references to tokens.
     * Tokens are freed in parser_free via cur/peek, and the rest leak
     * (acceptable for a script interpreter that runs once and exits). */
    parser->cur_token = parser->peek_token;
    parser->peek_token = lexer_next_token(parser->lexer);
    if (parser->cur_token) {
        parser_track_delims(parser, parser->cur_token);
        parser_report_illegal(parser, parser->cur_token);
    }
}

static int parser_cur_token_is(Parser* parser, MZTokenType type) {
    return parser->cur_token->type == type;
}

static int parser_peek_token_is(Parser* parser, MZTokenType type) {
    return parser->peek_token->type == type;
}

static int parser_expect_peek(Parser* parser, MZTokenType type) {
    if (parser_peek_token_is(parser, type)) {
        parser_next_token(parser);
        return 1;
    }
    return 0;
}

static int parser_expect_cur(Parser* parser, MZTokenType type) {
    if (parser_cur_token_is(parser, type)) {
        parser_next_token(parser);
        return 1;
    }
    return 0;
}

static void parser_add_error_full(Parser* parser, const char* msg, const char* code) {
    parser->errors = static_cast<char**>(realloc(parser->errors, sizeof(char*) * (parser->error_count + 1)));
    char buf[256];
    snprintf(buf, sizeof(buf), "Line %d: %s", parser->cur_token->line, msg);
    parser->errors[parser->error_count] = strdup(buf);
    parser->error_count++;

    if (parser->diag) {
        Token* tok = parser->cur_token;
        char found[128];
        token_describe(tok, found, sizeof(found));
        const char* use = code;
        if (!use) use = (tok->type == TOKEN_EOF) ? "PARSE005" : "PARSE001";
        mz_diag_emit_code(parser->diag, use,
                          tok->line, tok->column, tok->line, token_end_column(tok),
                          "%s; found %s", msg, found);
    }
}

static void parser_add_error(Parser* parser, const char* msg) {
    parser_add_error_full(parser, msg, NULL);
}

/* Precise unbalanced-delimiter error: names the expected closer and the
 * position of the matching opening delimiter when one is tracked. */
static void parser_add_delim_error(Parser* parser, const char* expected) {
    char msg[256];
    Token* tok = parser->cur_token;
    if (parser->open_count > 0) {
        MZOpenDelim* od = &parser->open[parser->open_count - 1];
        snprintf(msg, sizeof(msg), "Expected '%s' to match '%c' opened at line %d, column %d",
                 expected, od->ch, od->line, od->col);
    } else {
        snprintf(msg, sizeof(msg), "Expected '%s'", expected);
    }
    parser_add_error_full(parser, msg, "PARSE002");
    if (parser->diag) {
        char found[128];
        token_describe(tok, found, sizeof(found));
        mz_diag_set_help(parser->diag, "add the closing '%s' before %s", expected, found);
    }
}

static int parser_cur_is_type_keyword(Parser* parser) {
    MZTokenType t = parser->cur_token->type;
    return t == TOKEN_IDENT;  /* type names are identifiers */
}

/* --- Literal parsers (prefix) --- */

static ASTNode* parser_parse_identifier(Parser* parser) {
    return ast_node_new(NODE_IDENTIFIER, parser->cur_token);
}

static ASTNode* parser_parse_integer(Parser* parser) {
    IntegerLiteral* node = (IntegerLiteral*)ast_node_new(NODE_INTEGER, parser->cur_token);
    errno = 0;
    node->value = strtoll(parser->cur_token->literal, NULL, 10);
    if (errno == ERANGE) {
        char msg[160];
        snprintf(msg, sizeof(msg),
                 "integer literal '%s' is out of the 64-bit signed range",
                 parser->cur_token->literal);
        parser_add_error(parser, msg);
        return NULL;
    }
    return (ASTNode*)node;
}

static ASTNode* parser_parse_float(Parser* parser) {
    FloatLiteral* node = (FloatLiteral*)ast_node_new(NODE_FLOAT, parser->cur_token);
    node->value = atof(parser->cur_token->literal);
    return (ASTNode*)node;
}

static ASTNode* parser_parse_string(Parser* parser) {
    StringLiteral* node = (StringLiteral*)ast_node_new(NODE_STRING, parser->cur_token);
    node->value = strdup(parser->cur_token->literal);
    return (ASTNode*)node;
}

static ASTNode* parser_parse_boolean(Parser* parser) {
    BooleanLiteral* node = (BooleanLiteral*)ast_node_new(NODE_BOOLEAN, parser->cur_token);
    node->value = parser_cur_token_is(parser, TOKEN_TRUE) ? 1 : 0;
    return (ASTNode*)node;
}

static ASTNode* parser_parse_null(Parser* parser) {
    return ast_node_new(NODE_NULL, parser->cur_token);
}

static ASTNode* parser_parse_prefix(Parser* parser) {
    PrefixExpression* node = (PrefixExpression*)ast_node_new(NODE_PREFIX, parser->cur_token);
    parser_next_token(parser);
    node->operand = parser_parse_expression(parser, PREC_PREFIX);
    return (ASTNode*)node;
}

static ASTNode* parser_parse_grouped(Parser* parser) {
    parser_next_token(parser); /* skip ( */
    ASTNode* expr = parser_parse_expression(parser, PREC_LOWEST);
    if (!parser_expect_peek(parser, TOKEN_RPAREN)) {
        parser_add_delim_error(parser, ")");
        return NULL;
    }
    return expr;
}

static ASTNode* parser_parse_array(Parser* parser) {
    ArrayLiteral* node = (ArrayLiteral*)ast_node_new(NODE_ARRAY, parser->cur_token);
    node->count = 0;
    node->elements = NULL;

    if (parser_peek_token_is(parser, TOKEN_RBRACKET)) {
        parser_next_token(parser);
        return (ASTNode*)node;
    }

    parser_next_token(parser);
    ASTNode* elem = parser_parse_expression(parser, PREC_LOWEST);
    node->elements = elem;
    node->count = 1;
    ASTNode* last = elem;

    while (parser_peek_token_is(parser, TOKEN_COMMA)) {
        parser_next_token(parser); /* cur = comma */
        /* Allow trailing comma: [1, 2, ]  (also enables multi-line literals).
         * Leave cur at the comma so the following parser_expect_peek(] )
         * advances past it to the closing bracket. */
        if (parser_peek_token_is(parser, TOKEN_RBRACKET)) {
            break;
        }
        parser_next_token(parser);
        elem = parser_parse_expression(parser, PREC_LOWEST);
        last->next = elem;
        last = elem;
        node->count++;
    }

    if (!parser_expect_peek(parser, TOKEN_RBRACKET)) {
        parser_add_delim_error(parser, "]");
        return NULL;
    }
    return (ASTNode*)node;
}

/* --- Infix parsers --- */

static ASTNode* parser_parse_infix(Parser* parser, ASTNode* left) {
    InfixExpression* node = (InfixExpression*)ast_node_new(NODE_INFIX, parser->cur_token);
    node->left = left;
    MZTokenType op = parser->cur_token->type;
    Precedence prec;
    switch (op) {
        case TOKEN_PLUS: case TOKEN_MINUS: prec = PREC_SUM; break;
        case TOKEN_ASTERISK: case TOKEN_SLASH: case TOKEN_MODULO: prec = PREC_PRODUCT; break;
        case TOKEN_LT: case TOKEN_GT: case TOKEN_LTE: case TOKEN_GTE: prec = PREC_COMPARISON; break;
        case TOKEN_EQ: case TOKEN_NEQ: prec = PREC_EQUALITY; break;
        case TOKEN_AND: prec = PREC_AND; break;
        case TOKEN_OR: prec = PREC_OR; break;
        default: prec = PREC_LOWEST; break;
    }
    parser_next_token(parser);
    node->right = parser_parse_expression(parser, prec);
    return (ASTNode*)node;
}

static ASTNode* parser_parse_power(Parser* parser, ASTNode* left) {
    PowerExpression* node = (PowerExpression*)ast_node_new(NODE_POWER, parser->cur_token);
    node->left = left;
    parser_next_token(parser);
    node->right = parser_parse_expression(parser, PREC_POWER);
    return (ASTNode*)node;
}

static ASTNode* parser_parse_assign(Parser* parser, ASTNode* left) {
    AssignExpression* node = (AssignExpression*)ast_node_new(NODE_ASSIGN, parser->cur_token);
    node->left = left;
    node->value = NULL;
    parser_next_token(parser);
    node->value = parser_parse_expression(parser, PREC_LOWEST);
    return (ASTNode*)node;
}

static ASTNode* parser_parse_compound_assign(Parser* parser, ASTNode* left) {
    CompoundAssignExpression* node = (CompoundAssignExpression*)ast_node_new(NODE_COMPOUND_ASSIGN, parser->cur_token);
    node->target = left;
    node->op = parser->cur_token->type;
    node->value = NULL;
    parser_next_token(parser);
    node->value = parser_parse_expression(parser, PREC_LOWEST);
    return (ASTNode*)node;
}

static ASTNode* parser_parse_call(Parser* parser, ASTNode* function) {
    CallExpression* node = (CallExpression*)ast_node_new(NODE_CALL, parser->cur_token);
    node->function = function;
    node->arguments = NULL;
    node->arg_count = 0;

    if (parser_peek_token_is(parser, TOKEN_RPAREN)) {
        parser_next_token(parser);
        return (ASTNode*)node;
    }

    parser_next_token(parser);
    ASTNode* arg = parser_parse_expression(parser, PREC_LOWEST);
    node->arguments = arg;
    node->arg_count = 1;
    ASTNode* last = arg;

    while (parser_peek_token_is(parser, TOKEN_COMMA)) {
        parser_next_token(parser);
        parser_next_token(parser);
        arg = parser_parse_expression(parser, PREC_LOWEST);
        last->next = arg;
        last = arg;
        node->arg_count++;
    }

    if (!parser_expect_peek(parser, TOKEN_RPAREN)) {
        parser_add_delim_error(parser, ")");
        return NULL;
    }
    return (ASTNode*)node;
}

/* Method call: obj.method(args) */
static ASTNode* parser_parse_method_call_ext(Parser* parser, ASTNode* object, int safe_access) {
    /* cur is DOT or QUERY_DOT, advance to member name */
    parser_next_token(parser);
    if (!parser_cur_token_is(parser, TOKEN_IDENT)) {
        parser_add_error(parser, safe_access
            ? "Expected property or method name after '?.'"
            : "Expected method name after '.'");
        return NULL;
    }
    MethodCallExpression* node = (MethodCallExpression*)ast_node_new(NODE_METHOD_CALL, parser->cur_token);
    node->object = object;
    node->method = strdup(parser->cur_token->literal);
    node->arguments = NULL;
    node->arg_count = 0;
    node->safe_access = safe_access;

    if (parser_peek_token_is(parser, TOKEN_LPAREN)) {
        parser_next_token(parser); /* cur = ( */
        if (parser_peek_token_is(parser, TOKEN_RPAREN)) {
            parser_next_token(parser);
            return (ASTNode*)node;
        }
        parser_next_token(parser);
        ASTNode* arg = parser_parse_expression(parser, PREC_LOWEST);
        node->arguments = arg;
        node->arg_count = 1;
        ASTNode* last = arg;
        while (parser_peek_token_is(parser, TOKEN_COMMA)) {
            parser_next_token(parser);
            parser_next_token(parser);
            arg = parser_parse_expression(parser, PREC_LOWEST);
            last->next = arg;
            last = arg;
            node->arg_count++;
        }
        if (!parser_expect_peek(parser, TOKEN_RPAREN)) {
            parser_add_delim_error(parser, ")");
            return NULL;
        }
    }
    return (ASTNode*)node;
}

/* "obj.member" — plain property / method access. */
static ASTNode* parser_parse_method_call(Parser* parser, ASTNode* object) {
    return parser_parse_method_call_ext(parser, object, 0);
}

/* "obj?.member" — safe property access: a null receiver yields null instead
 * of a runtime error. Optional call arguments behave like "obj.member(...)",
 * but are only evaluated for a non-null receiver. */
static ASTNode* parser_parse_safe_method_call(Parser* parser, ASTNode* object) {
    return parser_parse_method_call_ext(parser, object, 1);
}

static ASTNode* parser_parse_index(Parser* parser, ASTNode* left) {
    IndexExpression* node = (IndexExpression*)ast_node_new(NODE_INDEX, parser->cur_token);
    node->left = left;
    parser_next_token(parser);
    node->index = parser_parse_expression(parser, PREC_LOWEST);
    if (!parser_expect_peek(parser, TOKEN_RBRACKET)) {
        parser_add_delim_error(parser, "]");
        return NULL;
    }
    return (ASTNode*)node;
}

/* Anonymous function expression: fn(params) { body } */
static int parser_parse_function_params(Parser* parser,
                                        char*** out_names,
                                        ASTNode*** out_defaults,
                                        int* out_count,
                                        char** out_rest);

static ASTNode* parser_parse_fn_expr(Parser* parser) {
    FunctionLiteral* node = (FunctionLiteral*)ast_node_new(NODE_FUNCTION, parser->cur_token);
    parser_next_token(parser); /* skip FN, cur = ( */

    if (!parser_cur_token_is(parser, TOKEN_LPAREN)) {
        parser_add_error(parser, "Expected '(' after fn");
        return NULL;
    }

    /* Parse parameters (defaults/rest supported, same grammar as fn decls) */
    node->param_count = 0;
    node->param_names = NULL;
    node->parameters = NULL;
    node->param_defaults = NULL;
    node->rest_param_name = NULL;
    node->name = NULL;

    if (!parser_parse_function_params(parser, &node->param_names,
                                      &node->param_defaults,
                                      &node->param_count,
                                      &node->rest_param_name)) {
        return NULL;
    }

    if (!parser_expect_peek(parser, TOKEN_RPAREN)) {
        parser_add_delim_error(parser, ")");
        return NULL;
    }

    /* Skip optional return type */
    if (parser_peek_token_is(parser, TOKEN_ARROW)) {
        parser_next_token(parser);
        parser_next_token(parser);
        while (parser_peek_token_is(parser, TOKEN_DOT)) {
            parser_next_token(parser);
            parser_next_token(parser);
        }
    }

    /* Parse body */
    node->body = parser_parse_block(parser);
    return (ASTNode*)node;
}

/* --- Block parsing: { statements } --- */

static ASTNode* parser_parse_block(Parser* parser) {
    /* Advance to { if it's in peek position (common after expression parsing) */
    if (!parser_cur_token_is(parser, TOKEN_LBRACE)) {
        if (!parser_expect_peek(parser, TOKEN_LBRACE)) {
            parser_add_error(parser, "Expected '{'");
            return NULL;
        }
    }
    /* cur = {, advance past it to first statement */
    parser_next_token(parser);

    BlockStatement* block = (BlockStatement*)ast_node_new(NODE_BLOCK, parser->cur_token);
    block->count = 0;
    block->statements = NULL;
    ASTNode* stmt = NULL;
    ASTNode* last = NULL;

    while (!parser_cur_token_is(parser, TOKEN_RBRACE) &&
           !parser_cur_token_is(parser, TOKEN_EOF)) {
        ASTNode* s = parser_parse_statement(parser);
        if (s) {
            if (!stmt) {
                stmt = s;
                last = s;
            } else {
                last->next = s;
                last = s;
            }
            block->count++;
        }
        /* Always advance past the statement's last token.
         * For block statements (if/while/for), cur = } (the block's own
         * closing brace). Advancing moves to the next statement or the
         * enclosing block's closing brace. */
        if (!parser_cur_token_is(parser, TOKEN_EOF)) {
            parser_next_token(parser);
        }
    }

    /* cur = } — don't consume, let caller handle */
    block->statements = stmt;
    return (ASTNode*)block;
}

/* --- Control flow parsers --- */

static ASTNode* parser_parse_if(Parser* parser) {
    IfExpression* node = (IfExpression*)ast_node_new(NODE_IF, parser->cur_token);
    parser_next_token(parser); /* skip IF, cur = first token of condition */
    node->condition = parser_parse_expression(parser, PREC_LOWEST);
    /* cur = last token of condition, peek = { */
    node->consequence = parser_parse_block(parser);
    /* cur = } */
    node->alternative = NULL;

    /* Check if peek is else (cur is still }) */
    if (parser_peek_token_is(parser, TOKEN_ELSE)) {
        parser_next_token(parser); /* cur = else, peek = { or if */
        if (parser_peek_token_is(parser, TOKEN_IF)) {
            /* else if */
            parser_next_token(parser); /* cur = if */
            node->alternative = parser_parse_if(parser);
            /* cur = } of else-if block */
        } else {
            /* else { } — peek is { */
            node->alternative = parser_parse_block(parser);
            /* cur = } of else block */
        }
    }
    /* cur = } (of if or else block) */
    return (ASTNode*)node;
}

static ASTNode* parser_parse_while(Parser* parser) {
    WhileExpression* node = (WhileExpression*)ast_node_new(NODE_WHILE, parser->cur_token);
    parser_next_token(parser); /* skip WHILE */
    node->condition = parser_parse_expression(parser, PREC_LOWEST);
    node->body = parser_parse_block(parser);
    return (ASTNode*)node;
}

static ASTNode* parser_parse_for(Parser* parser) {
    /* for item in arr { }  OR  for i = 0; i < n; i += 1 { } */
    parser_next_token(parser); /* skip FOR */

    /* Check for for-in: IDENT IN */
    if (parser_peek_token_is(parser, TOKEN_IN)) {
        ForInExpression* node = (ForInExpression*)ast_node_new(NODE_FOR_IN, parser->cur_token);
        node->variable = strdup(parser->cur_token->literal);
        node->iterable = NULL;
        node->body = NULL;
        parser_next_token(parser); /* skip IDENT, cur = IN */
        parser_next_token(parser); /* skip IN */
        node->iterable = parser_parse_expression(parser, PREC_LOWEST);
        node->body = parser_parse_block(parser);
        return (ASTNode*)node;
    }

    /* C-style for: i = 0; i < n; i += 1 { } */
    ForExpression* node = (ForExpression*)ast_node_new(NODE_FOR, parser->cur_token);
    node->initializer = NULL;
    node->condition = NULL;
    node->increment = NULL;
    node->body = NULL;

    /* Parse initializer (expression, typically assignment) */
    if (!parser_cur_token_is(parser, TOKEN_SEMICOLON)) {
        node->initializer = parser_parse_expression(parser, PREC_LOWEST);
    }
    /* cur = last token of init, peek = ; */
    if (!parser_expect_peek(parser, TOKEN_SEMICOLON)) {
        parser_add_error(parser, "Expected ';'");
        return NULL;
    }
    /* cur = ;, advance to condition */
    parser_next_token(parser);

    /* Parse condition */
    if (!parser_cur_token_is(parser, TOKEN_SEMICOLON)) {
        node->condition = parser_parse_expression(parser, PREC_LOWEST);
    }
    /* cur = last token of condition, peek = ; */
    if (!parser_expect_peek(parser, TOKEN_SEMICOLON)) {
        parser_add_error(parser, "Expected ';'");
        return NULL;
    }
    /* cur = ;, advance to increment */
    parser_next_token(parser);

    /* Parse increment */
    if (!parser_cur_token_is(parser, TOKEN_LBRACE)) {
        node->increment = parser_parse_expression(parser, PREC_LOWEST);
    }
    /* cur = last token of increment, peek = { */
    node->body = parser_parse_block(parser);
    return (ASTNode*)node;
}

/* Shared parameter-list parser for `fn name(...)` declarations and inline
 * `fn(...)` expressions. Grammar:
 *   params := ε | param ("," param)*
 *   param  := "..." IDENT                       (rest; must be last)
 *           |  IDENT type? ("=" default_expr)?
 *
 * Default expressions are parsed with PREC_LOWEST, so a bare comma or the
 * closing ')' terminates them. Validation performed here:
 *   - the rest parameter must be last (no params may follow it)
 *   - only one rest parameter is allowed
 *   - a required parameter cannot follow a defaulted parameter
 *     ("...rest" after defaulted params is allowed)
 * On success fills *out_names, *out_defaults (parallel array; NULL when no
 * parameter has a default), *out_count and *out_rest (NULL when absent).
 * Returns 1 on success, 0 after recording a parse error. */
static int parser_parse_function_params(Parser* parser,
                                        char*** out_names,
                                        ASTNode*** out_defaults,
                                        int* out_count,
                                        char** out_rest) {
    char** names = NULL;
    ASTNode** defaults = NULL;
    int count = 0;
    int seen_default = 0;
    int any_default = 0;

    *out_names = NULL;
    *out_defaults = NULL;
    *out_count = 0;
    *out_rest = NULL;

    if (parser_peek_token_is(parser, TOKEN_RPAREN)) return 1;

    do {
        parser_next_token(parser); /* cur = first token of this param */

        if (parser_cur_token_is(parser, TOKEN_ELLIPSIS)) {
            parser_next_token(parser); /* cur = rest name */
            if (!parser_cur_token_is(parser, TOKEN_IDENT)) {
                parser_add_error(parser, "Expected parameter name after '...'");
                return 0;
            }
            if (*out_rest) {
                parser_add_error(parser, "Only one rest parameter is allowed");
                return 0;
            }
            if (parser_peek_token_is(parser, TOKEN_COMMA)) {
                parser_add_error(parser, "Rest parameter must be the last parameter");
                return 0;
            }
            *out_rest = strdup(parser->cur_token->literal);
            continue;
        }

        if (!parser_cur_token_is(parser, TOKEN_IDENT)) {
            parser_add_error(parser, "Expected parameter name");
            return 0;
        }
        if (*out_rest) {
            parser_add_error(parser, "Rest parameter must be the last parameter");
            return 0;
        }

        count++;
        names = static_cast<char**>(realloc(names, sizeof(char*) * count));
        defaults = static_cast<ASTNode**>(realloc(defaults, sizeof(ASTNode*) * count));
        names[count - 1] = strdup(parser->cur_token->literal);
        defaults[count - 1] = NULL;

        /* Skip optional type annotation: : type (incl. dotted std.io.File) */
        if (parser_peek_token_is(parser, TOKEN_COLON)) {
            parser_next_token(parser); /* skip : */
            parser_next_token(parser); /* skip type name */
            while (parser_peek_token_is(parser, TOKEN_DOT)) {
                parser_next_token(parser);
                parser_next_token(parser);
            }
        }

        /* Optional default: = expr */
        if (parser_peek_token_is(parser, TOKEN_ASSIGN)) {
            parser_next_token(parser);  /* cur = '=' */
            parser_next_token(parser);  /* cur = first token of default expr */
            ASTNode* def = parser_parse_expression(parser, PREC_LOWEST);
            if (!def) return 0;
            defaults[count - 1] = def;
            seen_default = 1;
            any_default = 1;
        } else if (seen_default) {
            char msg[192];
            snprintf(msg, sizeof(msg),
                     "required parameter '%s' cannot follow a parameter with a default value",
                     parser->cur_token->literal);
            parser_add_error(parser, msg);
            return 0;
        }
    } while (parser_peek_token_is(parser, TOKEN_COMMA) && (parser_next_token(parser), 1));

    *out_names = names;
    *out_count = count;
    if (any_default) *out_defaults = defaults;
    else free(defaults);
    return 1;
}

static ASTNode* parser_parse_func(Parser* parser) {
    /* fn name(params) -> ret_type { body } */
    FuncDeclaration* node = (FuncDeclaration*)ast_node_new(NODE_FUNC, parser->cur_token);
    parser_next_token(parser); /* skip FN */

    if (!parser_cur_token_is(parser, TOKEN_IDENT)) {
        parser_add_error(parser, "Expected function name");
        return NULL;
    }
    node->name = strdup(parser->cur_token->literal);
    node->rest_param_name = NULL;
    node->param_defaults = NULL;

    if (!parser_expect_peek(parser, TOKEN_LPAREN)) {
        parser_add_error(parser, "Expected '('");
        return NULL;
    }

    if (!parser_parse_function_params(parser, &node->param_names,
                                      &node->param_defaults,
                                      &node->param_count,
                                      &node->rest_param_name)) {
        return NULL;
    }

    if (!parser_expect_peek(parser, TOKEN_RPAREN)) {
        parser_add_delim_error(parser, ")");
        return NULL;
    }

    /* Skip optional return type: -> type */
    if (parser_peek_token_is(parser, TOKEN_ARROW)) {
        parser_next_token(parser); /* skip -> */
        parser_next_token(parser); /* skip return type name */
        /* Skip dotted type */
        while (parser_peek_token_is(parser, TOKEN_DOT)) {
            parser_next_token(parser);
            parser_next_token(parser);
        }
    }

    /* Parse body { } */
    node->body = parser_parse_block(parser);
    return (ASTNode*)node;
}

static ASTNode* parser_parse_match(Parser* parser) {
    /* match val { pat => body _ => body } */
    MatchExpression* node = (MatchExpression*)ast_node_new(NODE_MATCH, parser->cur_token);
    parser_next_token(parser); /* skip MATCH, cur = first token of value */
    node->value = parser_parse_expression(parser, PREC_LOWEST);
    /* cur = last token of value, peek = { */
    node->cases = NULL;
    node->default_case = NULL;

    /* Expect { in peek */
    if (!parser_expect_peek(parser, TOKEN_LBRACE)) {
        parser_add_error(parser, "Expected '{' after match value");
        return NULL;
    }
    /* cur = {, advance past it */
    parser_next_token(parser);

    ASTNode* last_case = NULL;

    while (!parser_cur_token_is(parser, TOKEN_RBRACE) &&
           !parser_cur_token_is(parser, TOKEN_EOF)) {
        /* Check for default: _ => body */
        if (parser_cur_token_is(parser, TOKEN_IDENT) &&
            strcmp(parser->cur_token->literal, "_") == 0) {
            /* cur = _, peek = => */
            if (!parser_expect_peek(parser, TOKEN_FATARROW)) {
                parser_add_error(parser, "Expected '=>'");
                return NULL;
            }
            /* cur = =>, advance to body */
            parser_next_token(parser);
            /* Parse body: either { block } or single expression */
            if (parser_cur_token_is(parser, TOKEN_LBRACE)) {
                node->default_case = parser_parse_block(parser);
            } else {
                node->default_case = parser_parse_expression(parser, PREC_LOWEST);
            }
        } else {
            /* Pattern case: pat => body */
            CaseClause* case_node = (CaseClause*)ast_node_new(NODE_CASE, parser->cur_token);
            case_node->pattern = parser_parse_expression(parser, PREC_LOWEST);
            /* cur = last token of pattern, peek = => */
            if (!parser_expect_peek(parser, TOKEN_FATARROW)) {
                parser_add_error(parser, "Expected '=>'");
                return NULL;
            }
            /* cur = =>, advance to body */
            parser_next_token(parser);
            if (parser_cur_token_is(parser, TOKEN_LBRACE)) {
                case_node->body = parser_parse_block(parser);
            } else {
                case_node->body = parser_parse_expression(parser, PREC_LOWEST);
            }

            if (!node->cases) {
                node->cases = (ASTNode*)case_node;
                last_case = (ASTNode*)case_node;
            } else {
                last_case->next = (ASTNode*)case_node;
                last_case = (ASTNode*)case_node;
            }
        }
        /* Advance to next case or } */
        if (!parser_cur_token_is(parser, TOKEN_RBRACE) &&
            !parser_cur_token_is(parser, TOKEN_EOF)) {
            parser_next_token(parser);
        }
    }

    /* cur = }, don't consume */
    return (ASTNode*)node;
}

static ASTNode* parser_parse_const(Parser* parser) {
    ConstStatement* node = (ConstStatement*)ast_node_new(NODE_CONST, parser->cur_token);
    parser_next_token(parser); /* skip CONST */

    if (!parser_cur_token_is(parser, TOKEN_IDENT)) {
        parser_add_error(parser, "Expected constant name");
        return NULL;
    }
    node->name = strdup(parser->cur_token->literal);

    /* Skip optional type annotation: : type */
    if (parser_peek_token_is(parser, TOKEN_COLON)) {
        parser_next_token(parser); /* skip : */
        parser_next_token(parser); /* skip type */
    }

    if (!parser_expect_peek(parser, TOKEN_ASSIGN)) {
        parser_add_error(parser, "Expected '='");
        return NULL;
    }

    parser_next_token(parser); /* skip = */
    node->value = parser_parse_expression(parser, PREC_LOWEST);
    return (ASTNode*)node;
}

static ASTNode* parser_parse_import(Parser* parser) {
    ImportStatement* node = (ImportStatement*)ast_node_new(NODE_IMPORT, parser->cur_token);
    parser_next_token(parser); /* skip IMPORT */

    if (!parser_cur_token_is(parser, TOKEN_IDENT)) {
        /* Common mistake: `import("math")` — imports are bare keyword
         * statements in Mozhi, not function calls. */
        if (parser->diag && parser_cur_token_is(parser, TOKEN_LPAREN)) {
            mz_diag_emit_code(parser->diag, "IMPORT002", parser->cur_token->line,
                              parser->cur_token->column,
                              parser->cur_token->line, token_end_column(parser->cur_token),
                              "import is a bare keyword statement, not a function call — "
                              "'import (...)' is not valid syntax");
            mz_diag_set_help(parser->diag, "write 'import math' (no parentheses, no quotes); "
                                           "aliased form: 'import alias from \"package\"'");
        }
        parser_add_error(parser, "Expected module name after 'import'");
        return NULL;
    }

    /* Capture the alias name (e.g. "http" in "import http from ...") */
    char alias[128] = {0};
    strncpy(alias, parser->cur_token->literal, sizeof(alias) - 1);

    /* Foreign-language import: import python "modules/math.py" as math
     * The language name is reserved grammar; conversion happens at load
     * time through the matching frontend (docs/UNIVERSAL_IMPORT.md). */
    if (parser_peek_token_is(parser, TOKEN_STRING)) {
        static const char* const known_langs[] = {
            "python", "javascript", "typescript", "c", "cpp", "rust",
            "go", "java", "kotlin", "swift", "zig", "lua", "ruby",
            "php", "csharp", NULL
        };
        int known = 0;
        for (int i = 0; known_langs[i]; i++) {
            if (strcmp(alias, known_langs[i]) == 0) { known = 1; break; }
        }
        if (!known) {
            if (parser->diag) {
                mz_diag_emit_code(parser->diag, "IMPORT003", parser->cur_token->line,
                                  parser->cur_token->column,
                                  parser->cur_token->line, token_end_column(parser->cur_token),
                                  "unknown import language '%s'", alias);
                mz_diag_set_help(parser->diag,
                                 "language imports look like: import python \"mod.py\" as mod\n"
                                 "  reserved languages: python, javascript, typescript, c, cpp, rust, go, java");
            }
            parser_add_error(parser, "Unknown language in 'import <lang> \"file\" as alias'");
            return NULL;
        }

        parser_next_token(parser); /* skip lang, cur = path string */
        node->import_lang = strdup(alias);
        node->import_path = strdup(parser->cur_token->literal);
        node->module_name = NULL;
        node->sub_modules = NULL;

        if (!parser_peek_token_is(parser, TOKEN_IDENT) ||
            strcmp(parser->peek_token->literal, "as") != 0) {
            parser_add_error(parser,
                             "Expected 'as <alias>' after the file path in a language import "
                             "(e.g. import python \"mod.py\" as mod)");
            return NULL;
        }
        parser_next_token(parser); /* cur = as */
        parser_next_token(parser); /* cur = alias ident */
        if (!parser_cur_token_is(parser, TOKEN_IDENT)) {
            parser_add_error(parser, "Expected alias name after 'as'");
            return NULL;
        }
        node->import_alias = strdup(parser->cur_token->literal);
        return (ASTNode*)node;
    }

    /* Check for the new "from" syntax: import alias from "package-name" */
    if (parser_peek_token_is(parser, TOKEN_IDENT) &&
        strcmp(parser->peek_token->literal, "from") == 0) {
        parser_next_token(parser); /* skip alias, cur = from */
        parser_next_token(parser); /* skip from, cur = string */

        if (!parser_cur_token_is(parser, TOKEN_STRING)) {
            /* `import X` followed by a `from <pkg> import ...` statement:
             * the 'from' the import parser sees belongs to the NEXT
             * statement. Say so instead of a confusing token error. */
            parser_add_error(parser,
                "Expected quoted package name after 'from' (syntax: "
                "import alias from \"package-name\"). If you meant a "
                "selective import, write it as its own statement "
                "(from <pkg> import name) placed before other imports");
            return NULL;
        }

        /* Build the canonical module name: alias|package-name */
        char buf[512] = {0};
        snprintf(buf, sizeof(buf), "%s|%s", alias, parser->cur_token->literal);

        /* Optional `as nickname` */
        node->module_name = strdup(buf);
        node->sub_modules = NULL;
        return (ASTNode*)node;
    }

    /* Old syntax: import name.subname.subsubname */
    char buf[256] = {0};
    strncpy(buf, parser->cur_token->literal, sizeof(buf) - 1);

    while (parser_peek_token_is(parser, TOKEN_DOT)) {
        parser_next_token(parser); /* skip to DOT */
        parser_next_token(parser); /* skip DOT, cur = next part */
        if (parser_cur_token_is(parser, TOKEN_IDENT)) {
            strncat(buf, ".", sizeof(buf) - strlen(buf) - 1);
            strncat(buf, parser->cur_token->literal, sizeof(buf) - strlen(buf) - 1);
        }
    }

    node->module_name = strdup(buf);
    node->sub_modules = NULL;

    /* Optional alias: `import math as m` binds the namespace under m.
     * The original module name and package metadata stay unchanged. */
    if (parser_peek_token_is(parser, TOKEN_IDENT) &&
        strcmp(parser->peek_token->literal, "as") == 0) {
        parser_next_token(parser); /* cur = as */
        parser_next_token(parser); /* cur = alias */
        if (!parser_cur_token_is(parser, TOKEN_IDENT)) {
            parser_add_error(parser, "Expected alias name after 'as'");
            return NULL;
        }
        node->import_alias = strdup(parser->cur_token->literal);
    }
    return (ASTNode*)node;
}

/* --- Selective package import: `from <pkg> import <name>, <name>, ...` ---
 *
 * Commits only when the statement starts with `from <ident>`, which was a
 * parse error before this form existed (two bare identifiers in a row are
 * not a valid expression), so no existing program changes meaning.
 * Each selected symbol is validated against the package's exports at
 * evaluation time (PKG010/PKG011). */
static ASTNode* parser_parse_from_import(Parser* parser) {
    ImportStatement* node = (ImportStatement*)ast_node_new(NODE_IMPORT, parser->cur_token);
    parser_next_token(parser); /* cur = package name */
    if (!parser_cur_token_is(parser, TOKEN_IDENT)) {
        parser_add_error(parser, "Expected package name after 'from'");
        return NULL;
    }

    char pkg[256] = {0};
    strncpy(pkg, parser->cur_token->literal, sizeof(pkg) - 1);
    while (parser_peek_token_is(parser, TOKEN_DOT)) {
        parser_next_token(parser); /* skip DOT */
        parser_next_token(parser); /* cur = next part */
        if (parser_cur_token_is(parser, TOKEN_IDENT)) {
            strncat(pkg, ".", sizeof(pkg) - strlen(pkg) - 1);
            strncat(pkg, parser->cur_token->literal, sizeof(pkg) - strlen(pkg) - 1);
        }
    }

    parser_next_token(parser); /* cur = expected 'import' */
    /* NOTE: 'import' lexes as the keyword TOKEN_IMPORT, never IDENT. */
    if (!parser_cur_token_is(parser, TOKEN_IMPORT)) {
        parser_add_error(parser,
                         "Expected 'import' after 'from <package>' "
                         "(e.g. 'from math import add, multiply')");
        return NULL;
    }

    node->module_name = strdup(pkg);
    node->import_alias = NULL;
    node->sub_modules = NULL;
    node->select_names = NULL;
    node->select_count = 0;

    int cap = 4;
    node->select_names = static_cast<char**>(malloc(sizeof(char*) * cap));
    if (!node->select_names) {
        parser_add_error(parser, "out of memory");
        return NULL;
    }
    for (;;) {
        parser_next_token(parser); /* cur = symbol name */
        if (!parser_cur_token_is(parser, TOKEN_IDENT)) {
            parser_add_error(parser, "Expected a name to import after 'import'");
            return NULL;
        }
        if (node->select_count == cap) {
            cap *= 2;
            node->select_names = static_cast<char**>(realloc(node->select_names, sizeof(char*) * cap));
            if (!node->select_names) {
                parser_add_error(parser, "out of memory");
                return NULL;
            }
        }
        node->select_names[node->select_count++] = strdup(parser->cur_token->literal);
        if (parser_peek_token_is(parser, TOKEN_COMMA)) {
            parser_next_token(parser); /* skip comma */
            continue;
        }
        break;
    }
    return (ASTNode*)node;
}

/* Stub parsers for struct/enum/trait/impl/try/defer */
static ASTNode* parser_parse_struct(Parser* parser) {
    StructDeclaration* node = (StructDeclaration*)ast_node_new(NODE_STRUCT, parser->cur_token);
    parser_next_token(parser); /* skip STRUCT */
    if (parser_cur_token_is(parser, TOKEN_IDENT)) {
        node->name = strdup(parser->cur_token->literal);
    } else {
        node->name = strdup("unknown");
        parser_add_error(parser, "Expected struct name");
    }
    node->fields = NULL;
    /* Skip the body { } */
    if (parser_peek_token_is(parser, TOKEN_LBRACE)) {
        parser_next_token(parser);
        node->fields = parser_parse_block(parser);
    }
    return (ASTNode*)node;
}

static ASTNode* parser_parse_enum(Parser* parser) {
    EnumDeclaration* node = (EnumDeclaration*)ast_node_new(NODE_ENUM, parser->cur_token);
    parser_next_token(parser); /* skip ENUM */
    if (parser_cur_token_is(parser, TOKEN_IDENT)) {
        node->name = strdup(parser->cur_token->literal);
    } else {
        node->name = strdup("unknown");
    }
    node->variants = NULL;
    if (parser_peek_token_is(parser, TOKEN_LBRACE)) {
        parser_next_token(parser);
        node->variants = parser_parse_block(parser);
    }
    return (ASTNode*)node;
}

static ASTNode* parser_parse_trait(Parser* parser) {
    TraitDeclaration* node = (TraitDeclaration*)ast_node_new(NODE_TRAIT, parser->cur_token);
    parser_next_token(parser); /* skip TRAIT */
    if (parser_cur_token_is(parser, TOKEN_IDENT)) {
        node->name = strdup(parser->cur_token->literal);
    } else {
        node->name = strdup("unknown");
    }
    node->methods = NULL;
    if (parser_peek_token_is(parser, TOKEN_LBRACE)) {
        parser_next_token(parser);
        node->methods = parser_parse_block(parser);
    }
    return (ASTNode*)node;
}

static ASTNode* parser_parse_impl(Parser* parser) {
    ImplDeclaration* node = (ImplDeclaration*)ast_node_new(NODE_IMPL, parser->cur_token);
    parser_next_token(parser); /* skip IMPL */
    node->trait_name = strdup(parser_cur_token_is(parser, TOKEN_IDENT) ? parser->cur_token->literal : "unknown");
    node->type_name = strdup("unknown");
    /* Skip "for Type" */
    if (parser_peek_token_is(parser, TOKEN_IDENT) &&
        strcmp(parser->peek_token->literal, "for") == 0) {
        parser_next_token(parser);
        if (parser_peek_token_is(parser, TOKEN_IDENT)) {
            parser_next_token(parser);
            free(node->type_name);
            node->type_name = strdup(parser->cur_token->literal);
        }
    }
    node->methods = NULL;
    if (parser_peek_token_is(parser, TOKEN_LBRACE)) {
        parser_next_token(parser);
        node->methods = parser_parse_block(parser);
    }
    return (ASTNode*)node;
}

static ASTNode* parser_parse_try(Parser* parser) {
    TryCatchExpression* node = (TryCatchExpression*)ast_node_new(NODE_TRY, parser->cur_token);
    parser_next_token(parser); /* skip TRY */
    node->try_body = parser_parse_block(parser);
    node->catch_body = NULL;
    node->error_var = NULL;
    /* Skip catch block if present */
    if (parser_cur_token_is(parser, TOKEN_CATCH)) {
        parser_next_token(parser);
        if (parser_cur_token_is(parser, TOKEN_IDENT)) {
            node->error_var = strdup(parser->cur_token->literal);
        }
        node->catch_body = parser_parse_block(parser);
    }
    return (ASTNode*)node;
}

static ASTNode* parser_parse_defer(Parser* parser) {
    DeferStatement* node = (DeferStatement*)ast_node_new(NODE_DEFER, parser->cur_token);
    parser_next_token(parser); /* skip DEFER */
    node->body = parser_parse_block(parser);
    return (ASTNode*)node;
}

/* --- Expression parser (Pratt) --- */

static ASTNode* parser_parse_expression(Parser* parser, Precedence prec) {
    if (parser->cur_token->type >= 256) {
        parser_add_error(parser, "Invalid token");
        return NULL;
    }
    PrefixParseFn prefix = parser->rules[parser->cur_token->type].prefix;
    if (!prefix) {
        Token* tok = parser->cur_token;
        char found[128];
        token_describe(tok, found, sizeof(found));
        char msg[192];
        snprintf(msg, sizeof(msg), "No prefix parse function: cannot start an expression with %s",
                 found);
        parser_add_error(parser, msg);
        if (parser->diag && tok->type != TOKEN_ILLEGAL) {
            /* For ILLEGAL tokens the LEX001 diagnostic is the root cause;
             * this expression-level error becomes a grouped cascade. */
            mz_diag_emit_code(parser->diag, "PARSE004", tok->line, tok->column,
                              tok->line, token_end_column(tok),
                              "an expression cannot start with %s", found);
            mz_diag_set_related(parser->diag, "LEX001");
        }
        return NULL;
    }
    ASTNode* left = prefix(parser);

    while (!parser_peek_token_is(parser, TOKEN_SEMICOLON) &&
           !parser_peek_token_is(parser, TOKEN_RBRACE) &&
           !parser_peek_token_is(parser, TOKEN_LBRACE) &&
           !parser_peek_token_is(parser, TOKEN_FATARROW) &&
           !parser_peek_token_is(parser, TOKEN_COMMA) &&
           !parser_peek_token_is(parser, TOKEN_RPAREN) &&
           !parser_peek_token_is(parser, TOKEN_RBRACKET) &&
           prec < parser->rules[parser->peek_token->type].precedence) {
        InfixParseFn infix = parser->rules[parser->peek_token->type].infix;
        if (!infix) return left;
        parser_next_token(parser);
        left = infix(parser, left);
    }
    return left;
}

static ASTNode* parser_parse_expression_statement(Parser* parser) {
    ExpressionStatement* node = (ExpressionStatement*)ast_node_new(NODE_EXPRESSION, parser->cur_token);
    node->expression = parser_parse_expression(parser, PREC_LOWEST);
    if (parser_peek_token_is(parser, TOKEN_SEMICOLON)) {
        parser_next_token(parser);
    }
    return (ASTNode*)node;
}

/* Parse a map/object literal: { key: value, key2: value2 }
 * Keys are identifiers (used literally, not evaluated) or strings.
 * Produces a NODE_MAP with parallel key/value lists. */
static ASTNode* parser_parse_map_literal(Parser* parser) {
    /* cur = { when called as prefix */
    parser_next_token(parser); /* skip {, cur = first key or } */

    MapLiteral* node = (MapLiteral*)ast_node_new(NODE_MAP, parser->cur_token);
    node->keys = NULL;
    node->values = NULL;
    node->count = 0;

    if (parser_cur_token_is(parser, TOKEN_RBRACE)) {
        /* Leave cur at } for the caller (expression context) */
        return (ASTNode*)node;
    }

    ASTNode* last_key = NULL;
    ASTNode* last_val = NULL;
    while (!parser_cur_token_is(parser, TOKEN_RBRACE) && !parser_cur_token_is(parser, TOKEN_EOF)) {
        /* key : value — key is an identifier or string */
        ASTNode* key;
        if (parser_cur_token_is(parser, TOKEN_STRING)) {
            key = parser_parse_string(parser);
        } else if (parser_cur_token_is(parser, TOKEN_IDENT)) {
            key = parser_parse_identifier(parser);
        } else {
            parser_add_error(parser, "Expected map key (identifier or string)");
            return NULL;
        }

        /* Expect : */
        if (!parser_expect_peek(parser, TOKEN_COLON)) {
            parser_add_error(parser, "Expected ':' in map literal");
            return NULL;
        }
        parser_next_token(parser); /* skip : to value */

        /* Parse value */
        ASTNode* value = parser_parse_expression(parser, PREC_LOWEST);

        if (!node->keys) {
            node->keys = key;
            node->values = value;
        } else {
            last_key->next = key;
            last_val->next = value;
        }
        last_key = key;
        last_val = value;
        node->count++;

        if (parser_peek_token_is(parser, TOKEN_COMMA)) {
            parser_next_token(parser); /* cur = comma */
            parser_next_token(parser); /* skip comma to next key */
        } else if (parser_peek_token_is(parser, TOKEN_RBRACE)) {
            /* value was a nested container that stopped at its own '}':
             * advance cur to THIS map's closing '}' */
            parser_next_token(parser);
            break;
        } else {
            break;
        }
    }

    /* Expect } — leave cur at } (caller advances in expression context) */
    if (!parser_cur_token_is(parser, TOKEN_RBRACE)) {
        if (!parser_expect_peek(parser, TOKEN_RBRACE)) {
            parser_add_error(parser, "Expected '}' in map literal");
            return NULL;
        }
    }

    return (ASTNode*)node;
}

/* --- Statement parser --- */

static ASTNode* parser_parse_statement(Parser* parser) {
    /* Selective package import: `from math import add, multiply`.
     * Commit only when 'from' is followed by an identifier — `from` used
     * as a variable keeps parsing as an expression. */
    if (parser_cur_token_is(parser, TOKEN_IDENT) &&
        strcmp(parser->cur_token->literal, "from") == 0 &&
        parser_peek_token_is(parser, TOKEN_IDENT)) {
        return parser_parse_from_import(parser);
    }
    switch (parser->cur_token->type) {
        case TOKEN_SEMICOLON:
            /* Empty statement: the caller advances past the ';'.
             * Needed because map literals end with cur on '}'. */
            return NULL;
        case TOKEN_CONST: return parser_parse_const(parser);
        case TOKEN_FN: return parser_parse_func(parser);
        case TOKEN_IF: return parser_parse_if(parser);
        case TOKEN_WHILE: return parser_parse_while(parser);
        case TOKEN_FOR: return parser_parse_for(parser);
        case TOKEN_MATCH: return parser_parse_match(parser);
        case TOKEN_RETURN: {
            ReturnStatement* node = (ReturnStatement*)ast_node_new(NODE_RETURN, parser->cur_token);
            /* A bare `return` must leave cur ON the `return` token, exactly
             * like break/continue: the enclosing parse_block advances once
             * past the statement's last token, landing on the block boundary.
             * Consuming the boundary here (the old behavior) made
             * `if c { return }` swallow the following statement into the
             * if-block, silently truncating everything after it. */
            if (!parser_peek_token_is(parser, TOKEN_RBRACE) &&
                !parser_peek_token_is(parser, TOKEN_EOF) &&
                !parser_peek_token_is(parser, TOKEN_SEMICOLON)) {
                parser_next_token(parser);
                node->value = parser_parse_expression(parser, PREC_LOWEST);
            }
            return (ASTNode*)node;
        }
        case TOKEN_BREAK:
            return ast_node_new(NODE_BREAK, parser->cur_token);
        case TOKEN_CONTINUE:
            return ast_node_new(NODE_CONTINUE, parser->cur_token);
        case TOKEN_IMPORT: return parser_parse_import(parser);
        case TOKEN_STRUCT: return parser_parse_struct(parser);
        case TOKEN_ENUM: return parser_parse_enum(parser);
        case TOKEN_TRAIT: return parser_parse_trait(parser);
        case TOKEN_IMPL: return parser_parse_impl(parser);
        case TOKEN_TRY: return parser_parse_try(parser);
        case TOKEN_DEFER: return parser_parse_defer(parser);
        case TOKEN_PUBLIC:
        case TOKEN_PRIVATE: {
            /* Visibility modifier. `pub` is recorded on function
             * declarations so package exports are tracked; other
             * statements accept and ignore it for now. */
            int was_public = parser->cur_token->type == TOKEN_PUBLIC;
            parser_next_token(parser);
            ASTNode* stmt = parser_parse_statement(parser);
            if (was_public && stmt && stmt->type == NODE_FUNC) {
                ((FuncDeclaration*)stmt)->is_public = 1;
            }
            return stmt;
        }
        default:
            return parser_parse_expression_statement(parser);
    }
}

/* --- Rule initialization --- */

static void parser_init_rules(Parser* parser) {
    memset(parser->rules, 0, sizeof(parser->rules));

    /* Prefix rules */
    parser->rules[TOKEN_IDENT].prefix = parser_parse_identifier;
    parser->rules[TOKEN_INT].prefix = parser_parse_integer;
    parser->rules[TOKEN_FLOAT].prefix = parser_parse_float;
    parser->rules[TOKEN_STRING].prefix = parser_parse_string;
    parser->rules[TOKEN_TRUE].prefix = parser_parse_boolean;
    parser->rules[TOKEN_FALSE].prefix = parser_parse_boolean;
    parser->rules[TOKEN_NULL].prefix = parser_parse_null;
    parser->rules[TOKEN_BANG].prefix = parser_parse_prefix;
    parser->rules[TOKEN_MINUS].prefix = parser_parse_prefix;
    parser->rules[TOKEN_LPAREN].prefix = parser_parse_grouped;
    parser->rules[TOKEN_LBRACKET].prefix = parser_parse_array;
    parser->rules[TOKEN_FN].prefix = parser_parse_fn_expr;
    parser->rules[TOKEN_LBRACE].prefix = parser_parse_map_literal;

    /* Infix rules - arithmetic */
    parser->rules[TOKEN_PLUS].infix = parser_parse_infix;
    parser->rules[TOKEN_PLUS].precedence = PREC_SUM;
    parser->rules[TOKEN_MINUS].infix = parser_parse_infix;
    parser->rules[TOKEN_MINUS].precedence = PREC_SUM;
    parser->rules[TOKEN_ASTERISK].infix = parser_parse_infix;
    parser->rules[TOKEN_ASTERISK].precedence = PREC_PRODUCT;
    parser->rules[TOKEN_SLASH].infix = parser_parse_infix;
    parser->rules[TOKEN_SLASH].precedence = PREC_PRODUCT;
    parser->rules[TOKEN_MODULO].infix = parser_parse_infix;
    parser->rules[TOKEN_MODULO].precedence = PREC_PRODUCT;
    parser->rules[TOKEN_POWER].infix = parser_parse_power;
    parser->rules[TOKEN_POWER].precedence = PREC_POWER;

    /* Infix rules - comparison */
    parser->rules[TOKEN_LT].infix = parser_parse_infix;
    parser->rules[TOKEN_LT].precedence = PREC_COMPARISON;
    parser->rules[TOKEN_GT].infix = parser_parse_infix;
    parser->rules[TOKEN_GT].precedence = PREC_COMPARISON;
    parser->rules[TOKEN_LTE].infix = parser_parse_infix;
    parser->rules[TOKEN_LTE].precedence = PREC_COMPARISON;
    parser->rules[TOKEN_GTE].infix = parser_parse_infix;
    parser->rules[TOKEN_GTE].precedence = PREC_COMPARISON;
    parser->rules[TOKEN_EQ].infix = parser_parse_infix;
    parser->rules[TOKEN_EQ].precedence = PREC_EQUALITY;
    parser->rules[TOKEN_NEQ].infix = parser_parse_infix;
    parser->rules[TOKEN_NEQ].precedence = PREC_EQUALITY;

    /* Infix rules - logical */
    parser->rules[TOKEN_AND].infix = parser_parse_infix;
    parser->rules[TOKEN_AND].precedence = PREC_AND;
    parser->rules[TOKEN_OR].infix = parser_parse_infix;
    parser->rules[TOKEN_OR].precedence = PREC_OR;

    /* Infix rules - assignment */
    parser->rules[TOKEN_ASSIGN].infix = parser_parse_assign;
    parser->rules[TOKEN_ASSIGN].precedence = PREC_ASSIGN;
    parser->rules[TOKEN_PLUS_ASSIGN].infix = parser_parse_compound_assign;
    parser->rules[TOKEN_PLUS_ASSIGN].precedence = PREC_ASSIGN;
    parser->rules[TOKEN_MINUS_ASSIGN].infix = parser_parse_compound_assign;
    parser->rules[TOKEN_MINUS_ASSIGN].precedence = PREC_ASSIGN;
    parser->rules[TOKEN_ASTERISK_ASSIGN].infix = parser_parse_compound_assign;
    parser->rules[TOKEN_ASTERISK_ASSIGN].precedence = PREC_ASSIGN;
    parser->rules[TOKEN_SLASH_ASSIGN].infix = parser_parse_compound_assign;
    parser->rules[TOKEN_SLASH_ASSIGN].precedence = PREC_ASSIGN;
    parser->rules[TOKEN_MODULO_ASSIGN].infix = parser_parse_compound_assign;
    parser->rules[TOKEN_MODULO_ASSIGN].precedence = PREC_ASSIGN;

    /* Infix rules - call, index, method */
    parser->rules[TOKEN_LPAREN].infix = parser_parse_call;
    parser->rules[TOKEN_LPAREN].precedence = PREC_CALL;
    parser->rules[TOKEN_LBRACKET].infix = parser_parse_index;
    parser->rules[TOKEN_LBRACKET].precedence = PREC_INDEX;
    parser->rules[TOKEN_DOT].infix = parser_parse_method_call;
    parser->rules[TOKEN_DOT].precedence = PREC_CALL;

    /* Safe navigation and null coalescing:
     *  - "?." binds at call precedence (like "."), so a?.b.c chains left.
     *  - "??" binds at the same precedence as 'or' (left-associative);
     *    no existing operator precedence changes. Laziness is applied at
     *    evaluation time (see eval_infix). */
    parser->rules[TOKEN_QUERY_DOT].infix = parser_parse_safe_method_call;
    parser->rules[TOKEN_QUERY_DOT].precedence = PREC_CALL;
    parser->rules[TOKEN_QUERY_QUERY].infix = parser_parse_infix;
    parser->rules[TOKEN_QUERY_QUERY].precedence = PREC_OR;
}

/* --- Public API --- */

Parser* parser_new(Lexer* lexer) {
    Parser* parser = static_cast<Parser*>(calloc(1, sizeof(Parser)));
    parser->lexer = lexer;
    parser->errors = NULL;
    parser->error_count = 0;
    parser_init_rules(parser);
    parser->cur_token = lexer_next_token(parser->lexer);
    parser->peek_token = lexer_next_token(parser->lexer);
    return parser;
}

void parser_free(Parser* parser) {
    for (int i = 0; i < parser->error_count; i++) {
        free(parser->errors[i]);
    }
    free(parser->errors);
    if (parser->cur_token) token_free(parser->cur_token);
    if (parser->peek_token) token_free(parser->peek_token);
    free(parser);
}

Program* parser_parse_program(Parser* parser) {
    Program* program = (Program*)ast_node_new(NODE_PROGRAM, parser->cur_token);
    program->statements = NULL;
    ASTNode* stmt = NULL;
    ASTNode* last = NULL;

    while (!parser_cur_token_is(parser, TOKEN_EOF)) {
        ASTNode* s = parser_parse_statement(parser);
        if (s) {
            if (!stmt) {
                stmt = s;
                last = s;
            } else {
                last->next = s;
                last = s;
            }
        }
        if (!parser_cur_token_is(parser, TOKEN_EOF)) {
            parser_next_token(parser);
        }
    }

    program->statements = stmt;
    return program;
}

void parser_errors_print(Parser* parser) {
    for (int i = 0; i < parser->error_count; i++) {
        fprintf(stderr, "Parse Error: %s\n", parser->errors[i]);
    }
}
