use crate::cursor::Cursor;
use crate::model::{keyword, Diagnostic, Lexed, Options, Position, Span, Token, OPERATORS};

pub struct Lexer<'a> {
    pub(crate) cursor: Cursor<'a>,
    pub(crate) options: Options,
    pub(crate) diagnostics: Vec<Diagnostic>,
    stopped: bool,
    truncated: bool,
    bytes: usize,
}

pub(crate) fn ident_start(ch: char) -> bool {
    ch == '_' || ch.is_alphabetic()
}

pub(crate) fn ident_continue(ch: char) -> bool {
    ident_start(ch)
        || ch.is_ascii_digit()
        || matches!(ch, '\u{0300}'..='\u{036f}' | '\u{0bbe}'..='\u{0bcd}' | '\u{0bd7}')
}

impl<'a> Lexer<'a> {
    pub fn new(source: &'a str, options: Options) -> Self {
        Self {
            cursor: Cursor::new(source),
            options,
            diagnostics: Vec::new(),
            stopped: false,
            truncated: false,
            bytes: source.len(),
        }
    }

    pub(crate) fn span(&self, start: Position) -> Span {
        Span {
            start,
            end: self.cursor.position(),
        }
    }

    pub(crate) fn token(
        &self,
        kind: &'static str,
        start: Position,
        value: Option<String>,
    ) -> Token {
        Token {
            kind,
            lexeme: self.cursor.slice_from(start).to_owned(),
            value,
            span: self.span(start),
        }
    }

    pub(crate) fn error(
        &mut self,
        code: &'static str,
        message: impl Into<String>,
        start: Position,
        help: &'static str,
    ) {
        if self.diagnostics.len() >= self.options.max_diagnostics {
            self.stopped = true;
            self.truncated = true;
            return;
        }
        self.diagnostics.push(Diagnostic {
            code,
            message: message.into(),
            span: self.span(start),
            help,
        });
    }

    pub fn scan(mut self) -> Lexed {
        let mut tokens = Vec::new();
        // A caller using Lexer directly still gets finite behavior for bad limits.
        if self.options.validate().is_err() {
            self.options = Options::default();
            let position = self.cursor.position();
            self.error(
                "MZL009",
                "invalid lexer resource limits",
                position,
                "all resource limits must be positive",
            );
            self.stopped = true;
            self.truncated = true;
        }
        while !self.cursor.at_end() && !self.stopped {
            let before = self.cursor.position();
            let token = self.next_token();
            debug_assert!(
                self.cursor.position().offset > before.offset,
                "lexer must make progress"
            );
            if self.options.include_trivia || !token.is_trivia() {
                if tokens.len() >= self.options.max_tokens {
                    self.error(
                        "MZL008",
                        "token limit reached",
                        token.span.start,
                        "raise --max-tokens or split the input",
                    );
                    self.truncated = true;
                    break;
                }
                tokens.push(token);
            }
        }
        let end = self.cursor.position();
        tokens.push(Token {
            kind: "EOF",
            lexeme: String::new(),
            value: None,
            span: Span { start: end, end },
        });
        Lexed {
            tokens,
            diagnostics: self.diagnostics,
            truncated: self.truncated,
            bytes: self.bytes,
        }
    }

    fn next_token(&mut self) -> Token {
        let start = self.cursor.position();
        let ch = self.cursor.peek().expect("scan checks EOF");
        if start.offset == 0 && ch == '\u{feff}' {
            self.cursor.advance();
            return self.token("BOM", start, None);
        }
        if ch.is_whitespace() {
            self.cursor.take_while(char::is_whitespace);
            return self.token("WHITESPACE", start, None);
        }
        if ch == '#' || self.cursor.starts_with("//") {
            self.cursor.take_while(|c| c != '\n' && c != '\r');
            return self.token("COMMENT", start, None);
        }
        if self.cursor.starts_with("/*") {
            return self.block_comment(start);
        }
        if ident_start(ch) {
            self.cursor.advance();
            self.cursor.take_while(ident_continue);
            let text = self.cursor.slice_from(start);
            return self.token(
                keyword(text).unwrap_or("IDENT"),
                start,
                Some(text.to_owned()),
            );
        }
        if ch.is_ascii_digit() {
            return self.number(start);
        }
        if ch == '"' || ch == '\'' {
            return self.quoted_string(start, ch);
        }
        if ch == '`' {
            return self.raw_string(start);
        }
        for &(spelling, kind) in OPERATORS {
            if self.cursor.consume(spelling) {
                return self.token(kind, start, None);
            }
        }
        self.cursor.advance();
        self.error(
            "MZL001",
            format!("unexpected character U+{:04X}", ch as u32),
            start,
            "remove the character or put text inside a quoted string",
        );
        self.token("ILLEGAL", start, None)
    }

    fn block_comment(&mut self, start: Position) -> Token {
        self.cursor.consume("/*");
        let mut depth = 1usize;
        let mut depth_reported = false;
        while !self.cursor.at_end() {
            if self.cursor.consume("/*") {
                depth += 1;
                if depth > self.options.max_comment_depth && !depth_reported {
                    self.error(
                        "MZL007",
                        "block comment nesting limit exceeded",
                        start,
                        "reduce comment nesting or raise --max-comment-depth",
                    );
                    depth_reported = true;
                }
            } else if self.cursor.consume("*/") {
                depth -= 1;
                if depth == 0 {
                    let kind = if depth_reported { "ILLEGAL" } else { "COMMENT" };
                    return self.token(kind, start, None);
                }
            } else {
                self.cursor.advance();
            }
        }
        self.error(
            "MZL004",
            "unterminated block comment",
            start,
            "add the missing */ delimiter",
        );
        self.token("ILLEGAL", start, None)
    }
}
