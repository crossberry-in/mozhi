#include "lexer.h"
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdio.h>

static void lexer_read_char(Lexer* lexer);
static char lexer_peek(Lexer* lexer);
static void lexer_skip_whitespace(Lexer* lexer);
static void lexer_skip_line_comment(Lexer* lexer);
static void lexer_skip_block_comment(Lexer* lexer, int start_line, int start_col);
static Token* lexer_read_string(Lexer* lexer);
static Token* lexer_read_number(Lexer* lexer);
static Token* lexer_read_identifier(Lexer* lexer);

void lexer_set_diagnostics(Lexer* lexer, MZDiagnostics* diag) {
    if (lexer) lexer->diag = diag;
}

Lexer* lexer_new(const char* source) {
    Lexer* lexer = static_cast<Lexer*>(malloc(sizeof(Lexer)));
    lexer->source = source;
    lexer->length = strlen(source);
    lexer->position = 0;
    lexer->read_position = 0;
    lexer->line = 1;
    lexer->column = 1;
    lexer->ch = 0;
    lexer_read_char(lexer);
    return lexer;
}

void lexer_free(Lexer* lexer) {
    free(lexer);
}

static void lexer_read_char(Lexer* lexer) {
    if (lexer->read_position >= lexer->length) {
        lexer->ch = 0;
    } else {
        lexer->ch = lexer->source[lexer->read_position];
    }
    lexer->position = lexer->read_position;
    lexer->read_position++;
    if (lexer->ch == '\n') {
        lexer->line++;
        lexer->column = 1;
    } else {
        lexer->column++;
    }
}

static char lexer_peek(Lexer* lexer) {
    if (lexer->read_position >= lexer->length) return 0;
    return lexer->source[lexer->read_position];
}

static void lexer_skip_whitespace(Lexer* lexer) {
    while (lexer->ch == ' ' || lexer->ch == '\t' || lexer->ch == '\r' || lexer->ch == '\n') {
        lexer_read_char(lexer);
    }
}

/* Skip single-line comments: # ... and // ... */
static void lexer_skip_line_comment(Lexer* lexer) {
    while (lexer->ch != '\n' && lexer->ch != 0) {
        lexer_read_char(lexer);
    }
}

/* Skip multi-line comments (C-style, with nesting support).
 * When a diagnostics sink is attached, an unterminated block comment
 * (end of input reached at depth > 0) is reported as LEX004. */
static void lexer_skip_block_comment(Lexer* lexer, int start_line, int start_col) {
    int depth = 1;
    lexer_read_char(lexer); /* skip the '*' */
    while (lexer->ch != 0 && depth > 0) {
        if (lexer->ch == '/' && lexer_peek(lexer) == '*') {
            depth++;
            lexer_read_char(lexer);
            lexer_read_char(lexer);
        } else if (lexer->ch == '*' && lexer_peek(lexer) == '/') {
            depth--;
            lexer_read_char(lexer);
            lexer_read_char(lexer);
        } else {
            lexer_read_char(lexer);
        }
    }
    if (depth > 0 && lexer->ch == 0 && lexer->diag) {
        mz_diag_emit_code(lexer->diag, "LEX004", start_line, start_col,
                          lexer->line, lexer->column,
                          "the block comment opened at line %d, column %d is never closed "
                          "with '*/' before the end of the input",
                          start_line, start_col);
        mz_diag_set_help(lexer->diag,
                         "add the closing '*/' for the comment that starts here");
    }
}

static int is_letter(char c) {
    return isalpha(c) || c == '_';
}

static int is_digit(char c) {
    return isdigit(c);
}

static MZTokenType lookup_keyword(const char* ident) {
    if (strcmp(ident, "const") == 0) return TOKEN_CONST;
    /* `let` is an alias for `const` (matches mozhi-fast and the docs) */
    if (strcmp(ident, "let") == 0) return TOKEN_CONST;
    if (strcmp(ident, "fn") == 0) return TOKEN_FN;
    if (strcmp(ident, "if") == 0) return TOKEN_IF;
    if (strcmp(ident, "else") == 0) return TOKEN_ELSE;
    if (strcmp(ident, "match") == 0) return TOKEN_MATCH;
    if (strcmp(ident, "while") == 0) return TOKEN_WHILE;
    if (strcmp(ident, "for") == 0) return TOKEN_FOR;
    if (strcmp(ident, "in") == 0) return TOKEN_IN;
    if (strcmp(ident, "break") == 0) return TOKEN_BREAK;
    if (strcmp(ident, "continue") == 0) return TOKEN_CONTINUE;
    if (strcmp(ident, "return") == 0) return TOKEN_RETURN;
    if (strcmp(ident, "import") == 0) return TOKEN_IMPORT;
    /* 'pub' and 'public' are both accepted visibility modifiers (spec:
     * `pub fn` marks package exports). */
    if (strcmp(ident, "pub") == 0) return TOKEN_PUBLIC;
    if (strcmp(ident, "public") == 0) return TOKEN_PUBLIC;
    if (strcmp(ident, "private") == 0) return TOKEN_PRIVATE;
    if (strcmp(ident, "struct") == 0) return TOKEN_STRUCT;
    if (strcmp(ident, "enum") == 0) return TOKEN_ENUM;
    if (strcmp(ident, "trait") == 0) return TOKEN_TRAIT;
    if (strcmp(ident, "impl") == 0) return TOKEN_IMPL;
    if (strcmp(ident, "async") == 0) return TOKEN_ASYNC;
    if (strcmp(ident, "await") == 0) return TOKEN_AWAIT;
    if (strcmp(ident, "try") == 0) return TOKEN_TRY;
    if (strcmp(ident, "catch") == 0) return TOKEN_CATCH;
    if (strcmp(ident, "throw") == 0) return TOKEN_THROW;
    if (strcmp(ident, "defer") == 0) return TOKEN_DEFER;
    if (strcmp(ident, "true") == 0) return TOKEN_TRUE;
    if (strcmp(ident, "false") == 0) return TOKEN_FALSE;
    if (strcmp(ident, "null") == 0) return TOKEN_NULL;
    if (strcmp(ident, "and") == 0) return TOKEN_AND;
    if (strcmp(ident, "or") == 0) return TOKEN_OR;
    if (strcmp(ident, "not") == 0) return TOKEN_BANG;
    /* self is kept as a regular identifier for method bodies */
    return TOKEN_IDENT;
}

static Token* lexer_read_string(Lexer* lexer) {
    int line = lexer->line;
    int col = lexer->column;
    lexer_read_char(lexer); /* skip opening " */
    
    /* Build string with escape sequence processing */
    char* buf = static_cast<char*>(malloc(256));
    int buf_len = 0;
    int buf_cap = 256;
    
    while (lexer->ch != '"' && lexer->ch != 0) {
        if (lexer->ch == '\\' && lexer->position + 1 < lexer->length) {
            /* Escape sequence */
            char next = lexer->source[lexer->position + 1];
            char escape_char;
            int esc_line = lexer->line;
            int esc_col = lexer->column;
            switch (next) {
                case 'n': escape_char = '\n'; break;
                case 't': escape_char = '\t'; break;
                case 'r': escape_char = '\r'; break;
                case '"': escape_char = '"'; break;
                case '\\': escape_char = '\\'; break;
                case '0': escape_char = '\0'; break;
                default:
                    escape_char = next;
                    if (lexer->diag) {
                        mz_diag_emit_code(lexer->diag, "LEX003", esc_line, esc_col + 1,
                                          esc_line, esc_col + 2,
                                          "'\\%c' is not a recognized escape sequence "
                                          "(supported: \\n, \\t, \\r, \\\", \\\\ or \\0)", next);
                        mz_diag_set_help(lexer->diag,
                                         "the sequence is kept literally; if a backslash was "
                                         "intended literally, escape it as \\\\ ");
                    }
                    break;
            }
            if (buf_len + 1 >= buf_cap) {
                buf_cap *= 2;
                buf = static_cast<char*>(realloc(buf, buf_cap));
            }
            buf[buf_len++] = escape_char;
            lexer_read_char(lexer); /* skip backslash */
            lexer_read_char(lexer); /* skip escaped char */
        } else {
            if (buf_len + 1 >= buf_cap) {
                buf_cap *= 2;
                buf = static_cast<char*>(realloc(buf, buf_cap));
            }
            buf[buf_len++] = lexer->ch;
            lexer_read_char(lexer);
        }
    }
    buf[buf_len] = 0;

    if (lexer->ch == 0 && lexer->diag) {
        /* Reached end of input without a closing quote: the token is still
         * produced (legacy behavior) but the problem is reported. */
        mz_diag_emit_code(lexer->diag, "LEX002", line, col,
                          lexer->line, lexer->column,
                          "the string literal starting at line %d, column %d has no "
                          "closing double quote before the end of the input",
                          line, col);
        mz_diag_set_help(lexer->diag, "add the missing closing quote '\"'");
    }
    
    Token* tok = token_create(TOKEN_STRING, buf, line, col);
    free(buf);
    return tok;
}

static Token* lexer_read_number(Lexer* lexer) {
    int line = lexer->line;
    int col = lexer->column;
    int start = lexer->position;
    int is_float = 0;
    while (is_digit(lexer->ch) || lexer->ch == '.') {
        /* A dot only belongs to the number when followed by a digit
         * (e.g. 3.14). A trailing dot like `5.bxor` is a method call
         * on the number — emitting it as DOT keeps method chains on
         * integer literals parseable and gives precise errors. */
        if (lexer->ch == '.') {
            char nxt = (lexer->read_position < lexer->length)
                       ? lexer->source[lexer->read_position] : 0;
            if (!is_digit(nxt)) break;
            is_float = 1;
        }
        lexer_read_char(lexer);
    }
    int len = lexer->position - start;
    char* str = static_cast<char*>(malloc(len + 1));
    memcpy(str, lexer->source + start, len);
    str[len] = 0;
    Token* tok = token_create(is_float ? TOKEN_FLOAT : TOKEN_INT, str, line, col);
    free(str);
    return tok;
}

static Token* lexer_read_identifier(Lexer* lexer) {
    int line = lexer->line;
    int col = lexer->column;
    int start = lexer->position;
    while (is_letter(lexer->ch) || is_digit(lexer->ch)) {
        lexer_read_char(lexer);
    }
    int len = lexer->position - start;
    char* str = static_cast<char*>(malloc(len + 1));
    memcpy(str, lexer->source + start, len);
    str[len] = 0;
    MZTokenType type = lookup_keyword(str);
    Token* tok = token_create(type, str, line, col);
    free(str);
    return tok;
}

Token* lexer_next_token(Lexer* lexer) {
    Token* tok;

    /* Skip whitespace and comments */
    for (;;) {
        lexer_skip_whitespace(lexer);
        if (lexer->ch == '#') {
            lexer_skip_line_comment(lexer);
            continue;
        }
        if (lexer->ch == '/' && lexer_peek(lexer) == '/') {
            lexer_skip_line_comment(lexer);
            continue;
        }
        if (lexer->ch == '/' && lexer_peek(lexer) == '*') {
            int bc_line = lexer->line;
            int bc_col = lexer->column;
            lexer_read_char(lexer); /* skip '/' */
            lexer_skip_block_comment(lexer, bc_line, bc_col);
            continue;
        }
        break;
    }

    int line = lexer->line;
    int col = lexer->column;

    switch (lexer->ch) {
        case '=':
            if (lexer_peek(lexer) == '=') {
                lexer_read_char(lexer);
                tok = token_create(TOKEN_EQ, "==", line, col);
            } else if (lexer_peek(lexer) == '>') {
                lexer_read_char(lexer);
                tok = token_create(TOKEN_FATARROW, "=>", line, col);
            } else {
                tok = token_create(TOKEN_ASSIGN, "=", line, col);
            }
            lexer_read_char(lexer);
            break;
        case '+':
            if (lexer_peek(lexer) == '=') {
                lexer_read_char(lexer);
                tok = token_create(TOKEN_PLUS_ASSIGN, "+=", line, col);
            } else {
                tok = token_create(TOKEN_PLUS, "+", line, col);
            }
            lexer_read_char(lexer);
            break;
        case '-':
            if (lexer_peek(lexer) == '>') {
                lexer_read_char(lexer);
                tok = token_create(TOKEN_ARROW, "->", line, col);
            } else if (lexer_peek(lexer) == '=') {
                lexer_read_char(lexer);
                tok = token_create(TOKEN_MINUS_ASSIGN, "-=", line, col);
            } else {
                tok = token_create(TOKEN_MINUS, "-", line, col);
            }
            lexer_read_char(lexer);
            break;
        case '*':
            if (lexer_peek(lexer) == '*') {
                lexer_read_char(lexer);
                tok = token_create(TOKEN_POWER, "**", line, col);
            } else if (lexer_peek(lexer) == '=') {
                lexer_read_char(lexer);
                tok = token_create(TOKEN_ASTERISK_ASSIGN, "*=", line, col);
            } else {
                tok = token_create(TOKEN_ASTERISK, "*", line, col);
            }
            lexer_read_char(lexer);
            break;
        case '/':
            if (lexer_peek(lexer) == '=') {
                lexer_read_char(lexer);
                tok = token_create(TOKEN_SLASH_ASSIGN, "/=", line, col);
            } else {
                tok = token_create(TOKEN_SLASH, "/", line, col);
            }
            lexer_read_char(lexer);
            break;
        case '%':
            if (lexer_peek(lexer) == '=') {
                lexer_read_char(lexer);
                tok = token_create(TOKEN_MODULO_ASSIGN, "%=", line, col);
            } else {
                tok = token_create(TOKEN_MODULO, "%", line, col);
            }
            lexer_read_char(lexer);
            break;
        case '!':
            if (lexer_peek(lexer) == '=') {
                lexer_read_char(lexer);
                tok = token_create(TOKEN_NEQ, "!=", line, col);
            } else {
                tok = token_create(TOKEN_BANG, "!", line, col);
            }
            lexer_read_char(lexer);
            break;
        case '<':
            if (lexer_peek(lexer) == '=') {
                lexer_read_char(lexer);
                tok = token_create(TOKEN_LTE, "<=", line, col);
            } else {
                tok = token_create(TOKEN_LT, "<", line, col);
            }
            lexer_read_char(lexer);
            break;
        case '>':
            if (lexer_peek(lexer) == '=') {
                lexer_read_char(lexer);
                tok = token_create(TOKEN_GTE, ">=", line, col);
            } else {
                tok = token_create(TOKEN_GT, ">", line, col);
            }
            lexer_read_char(lexer);
            break;
        case '(':
            tok = token_create(TOKEN_LPAREN, "(", line, col);
            lexer_read_char(lexer);
            break;
        case ')':
            tok = token_create(TOKEN_RPAREN, ")", line, col);
            lexer_read_char(lexer);
            break;
        case '{':
            tok = token_create(TOKEN_LBRACE, "{", line, col);
            lexer_read_char(lexer);
            break;
        case '}':
            tok = token_create(TOKEN_RBRACE, "}", line, col);
            lexer_read_char(lexer);
            break;
        case '[':
            tok = token_create(TOKEN_LBRACKET, "[", line, col);
            lexer_read_char(lexer);
            break;
        case ']':
            tok = token_create(TOKEN_RBRACKET, "]", line, col);
            lexer_read_char(lexer);
            break;
        case ',':
            tok = token_create(TOKEN_COMMA, ",", line, col);
            lexer_read_char(lexer);
            break;
        case ';':
            tok = token_create(TOKEN_SEMICOLON, ";", line, col);
            lexer_read_char(lexer);
            break;
        case ':':
            if (lexer_peek(lexer) == ':') {
                lexer_read_char(lexer);
                tok = token_create(TOKEN_COLON_COLON, "::", line, col);
            } else {
                tok = token_create(TOKEN_COLON, ":", line, col);
            }
            lexer_read_char(lexer);
            break;
        case '.':
            if (lexer_peek(lexer) == '.') {
                /* "..." (rest parameter). A bare ".." is not a Mozhi token. */
                lexer_read_char(lexer); /* ch = second dot */
                if (lexer_peek(lexer) == '.') {
                    lexer_read_char(lexer); /* ch = third dot */
                    lexer_read_char(lexer);
                    tok = token_create(TOKEN_ELLIPSIS, "...", line, col);
                } else {
                    lexer_read_char(lexer);
                    tok = token_create(TOKEN_ILLEGAL, "..", line, col);
                }
            } else {
                tok = token_create(TOKEN_DOT, ".", line, col);
                lexer_read_char(lexer);
            }
            break;
        case '?':
            /* "?." (safe property access) and "??" (null coalescing).
             * A lone '?' is reserved — reported as illegal with a hint. */
            if (lexer_peek(lexer) == '.') {
                lexer_read_char(lexer);
                lexer_read_char(lexer);
                tok = token_create(TOKEN_QUERY_DOT, "?.", line, col);
            } else if (lexer_peek(lexer) == '?') {
                lexer_read_char(lexer);
                lexer_read_char(lexer);
                tok = token_create(TOKEN_QUERY_QUERY, "??", line, col);
            } else {
                lexer_read_char(lexer);
                tok = token_create(TOKEN_ILLEGAL, "?", line, col);
            }
            break;
        case '"':
            tok = lexer_read_string(lexer);
            lexer_read_char(lexer); /* skip closing " */
            break;
        case 0:
            tok = token_create(TOKEN_EOF, "", line, col);
            break;
        default:
            if (is_letter(lexer->ch)) {
                tok = lexer_read_identifier(lexer);
            } else if (is_digit(lexer->ch)) {
                tok = lexer_read_number(lexer);
            } else {
                char buf[2] = {lexer->ch, 0};
                tok = token_create(TOKEN_ILLEGAL, buf, line, col);
                lexer_read_char(lexer);
            }
            break;
    }

    return tok;
}
