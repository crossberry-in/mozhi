//! Owned token output: no lifetimes tied to a CLI input buffer.
use std::fmt;

/// Byte offset is zero based; line and column are one based.
/// Column counts Unicode scalar values, not display cells or UTF-16 units.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Position {
    pub offset: usize,
    pub line: usize,
    pub column: usize,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Span {
    pub start: Position,
    pub end: Position,
}

impl Span {
    pub fn byte_len(self) -> usize {
        self.end.offset - self.start.offset
    }

    pub fn is_empty(self) -> bool {
        self.start.offset == self.end.offset
    }
}

/// Token spelling is always the exact source slice, including quote delimiters.
/// Value is decoded for strings and separator-free for numeric literals.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Token {
    pub kind: &'static str,
    pub lexeme: String,
    pub value: Option<String>,
    pub span: Span,
}

impl Token {
    pub fn is_trivia(&self) -> bool {
        matches!(self.kind, "WHITESPACE" | "COMMENT" | "BOM")
    }

    pub fn is_literal(&self) -> bool {
        matches!(
            self.kind,
            "INT" | "FLOAT" | "STRING" | "RAW_STRING" | "TRUE" | "FALSE" | "NULL"
        )
    }

    pub fn is_error(&self) -> bool {
        self.kind == "ILLEGAL"
    }
}

/// Codes are specific to this tooling lexer, not the interpreter's diagnostics.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Diagnostic {
    pub code: &'static str,
    pub message: String,
    pub span: Span,
    pub help: &'static str,
}

impl fmt::Display for Diagnostic {
    fn fmt(&self, out: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(
            out,
            "{}:{}: {}: {}",
            self.span.start.line, self.span.start.column, self.code, self.message
        )
    }
}

#[derive(Clone, Copy, Debug)]
pub struct Options {
    pub include_trivia: bool,
    pub max_tokens: usize,
    pub max_diagnostics: usize,
    pub max_comment_depth: usize,
}

impl Default for Options {
    fn default() -> Self {
        Self {
            include_trivia: false,
            max_tokens: 250_000,
            max_diagnostics: 100,
            max_comment_depth: 256,
        }
    }
}

impl Options {
    pub fn validate(self) -> Result<Self, &'static str> {
        if self.max_tokens == 0 {
            return Err("max_tokens must be positive");
        }
        if self.max_diagnostics == 0 {
            return Err("max_diagnostics must be positive");
        }
        if self.max_comment_depth == 0 {
            return Err("max_comment_depth must be positive");
        }
        Ok(self)
    }
}

#[derive(Clone, Debug)]
pub struct Lexed {
    pub tokens: Vec<Token>,
    pub diagnostics: Vec<Diagnostic>,
    pub truncated: bool,
    pub bytes: usize,
}

impl Lexed {
    pub fn success(&self) -> bool {
        self.diagnostics.is_empty() && !self.truncated
    }

    pub fn significant_count(&self) -> usize {
        self.tokens
            .iter()
            .filter(|t| !t.is_trivia() && t.kind != "EOF")
            .count()
    }
}

/// let/const follows the interpreter; func is a tooling alias for fn.
/// Other tokens are tooling features and may not be executable in Mozhi 3.9.
pub fn keyword(word: &str) -> Option<&'static str> {
    match word {
        "let" | "const" => Some("CONST"),
        "fn" | "func" => Some("FN"),
        "if" => Some("IF"),
        "else" => Some("ELSE"),
        "match" => Some("MATCH"),
        "while" => Some("WHILE"),
        "for" => Some("FOR"),
        "in" => Some("IN"),
        "break" => Some("BREAK"),
        "continue" => Some("CONTINUE"),
        "return" => Some("RETURN"),
        "import" => Some("IMPORT"),
        "public" => Some("PUBLIC"),
        "private" => Some("PRIVATE"),
        "struct" => Some("STRUCT"),
        "enum" => Some("ENUM"),
        "trait" => Some("TRAIT"),
        "impl" => Some("IMPL"),
        "async" => Some("ASYNC"),
        "await" => Some("AWAIT"),
        "try" => Some("TRY"),
        "catch" => Some("CATCH"),
        "throw" => Some("THROW"),
        "defer" => Some("DEFER"),
        "true" => Some("TRUE"),
        "false" => Some("FALSE"),
        "null" => Some("NULL"),
        "and" => Some("AND"),
        "or" => Some("OR"),
        "not" => Some("BANG"),
        _ => None,
    }
}

// Longest spelling first is important: ** before *, ... before . . . .
pub const OPERATORS: &[(&str, &str)] = &[
    ("...", "ELLIPSIS"),
    ("**", "POWER"),
    ("+=", "PLUS_ASSIGN"),
    ("-=", "MINUS_ASSIGN"),
    ("*=", "ASTERISK_ASSIGN"),
    ("/=", "SLASH_ASSIGN"),
    ("%=", "MODULO_ASSIGN"),
    ("<=", "LTE"),
    (">=", "GTE"),
    ("==", "EQ"),
    ("!=", "NEQ"),
    ("::", "COLON_COLON"),
    ("?.", "QUERY_DOT"),
    ("??", "QUERY_QUERY"),
    ("->", "ARROW"),
    ("=>", "FATARROW"),
    ("=", "ASSIGN"),
    ("+", "PLUS"),
    ("-", "MINUS"),
    ("!", "BANG"),
    ("*", "ASTERISK"),
    ("/", "SLASH"),
    ("%", "MODULO"),
    ("<", "LT"),
    (">", "GT"),
    (",", "COMMA"),
    (";", "SEMICOLON"),
    (":", "COLON"),
    (".", "DOT"),
    ("(", "LPAREN"),
    (")", "RPAREN"),
    ("{", "LBRACE"),
    ("}", "RBRACE"),
    ("[", "LBRACKET"),
    ("]", "RBRACKET"),
];
