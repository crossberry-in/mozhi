#ifndef TOKEN_H
#define TOKEN_H

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    TOKEN_EOF,
    TOKEN_ILLEGAL,

    // Literals
    TOKEN_IDENT,
    TOKEN_INT,
    TOKEN_FLOAT,
    TOKEN_STRING,
    TOKEN_INTERPOLATED,

    // Assignment operators
    TOKEN_ASSIGN,       // =
    TOKEN_PLUS_ASSIGN,  // +=
    TOKEN_MINUS_ASSIGN, // -=
    TOKEN_ASTERISK_ASSIGN, // *=
    TOKEN_SLASH_ASSIGN, // /=
    TOKEN_MODULO_ASSIGN,// %=

    // Arithmetic operators
    TOKEN_PLUS,         // +
    TOKEN_MINUS,        // -
    TOKEN_BANG,         // !
    TOKEN_ASTERISK,     // *
    TOKEN_SLASH,        // /
    TOKEN_MODULO,       // %
    TOKEN_POWER,        // **
    TOKEN_ELLIPSIS,     // ...

    // Comparison operators
    TOKEN_LT,           // <
    TOKEN_GT,           // >
    TOKEN_LTE,          // <=
    TOKEN_GTE,          // >=
    TOKEN_EQ,           // ==
    TOKEN_NEQ,          // !=

    // Logical operators
    TOKEN_AND,          // and
    TOKEN_OR,           // or

    // Delimiters
    TOKEN_COMMA,        // ,
    TOKEN_SEMICOLON,    // ;
    TOKEN_COLON,        // :
    TOKEN_COLON_COLON,  // ::
    TOKEN_DOT,          // .
    TOKEN_QUERY_DOT,    // ?.
    TOKEN_QUERY_QUERY,  // ??
    TOKEN_ARROW,        // ->
    TOKEN_FATARROW,     // =>

    // Brackets
    TOKEN_LPAREN,       // (
    TOKEN_RPAREN,       // )
    TOKEN_LBRACE,       // {
    TOKEN_RBRACE,       // }
    TOKEN_LBRACKET,     // [
    TOKEN_RBRACKET,     // ]

    // Keywords
    TOKEN_CONST,        // const
    TOKEN_FN,           // fn
    TOKEN_IF,           // if
    TOKEN_ELSE,         // else
    TOKEN_MATCH,        // match
    TOKEN_WHILE,        // while
    TOKEN_FOR,          // for
    TOKEN_IN,           // in
    TOKEN_BREAK,        // break
    TOKEN_CONTINUE,     // continue
    TOKEN_RETURN,       // return
    TOKEN_IMPORT,       // import
    TOKEN_PUBLIC,       // public
    TOKEN_PRIVATE,      // private
    TOKEN_STRUCT,       // struct
    TOKEN_ENUM,         // enum
    TOKEN_TRAIT,        // trait
    TOKEN_IMPL,         // impl
    TOKEN_ASYNC,        // async
    TOKEN_AWAIT,        // await
    TOKEN_TRY,          // try
    TOKEN_CATCH,        // catch
    TOKEN_THROW,        // throw
    TOKEN_DEFER,        // defer
    TOKEN_TRUE,         // true
    TOKEN_FALSE,        // false
    TOKEN_NULL,         // null
} MZTokenType;

typedef struct {
    MZTokenType type;
    char* literal;
    int line;
    int column;
    /* 1 when literal points into the process-wide intern table (identifier
     * tokens). Interned literals are shared, never owned, and must not be
     * freed by token_free; env lookups exploit this for pointer equality. */
    unsigned int interned;
} Token;

Token* token_create(MZTokenType type, const char* literal, int line, int column);
void token_free(Token* token);
const char* token_type_name(MZTokenType type);

#ifdef __cplusplus
}
#endif

#endif
