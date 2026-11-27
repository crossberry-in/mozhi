use crate::model::{Position, Token};
use crate::scanner::Lexer;

impl Lexer<'_> {
    pub(crate) fn quoted_string(&mut self, start: Position, quote: char) -> Token {
        self.cursor.advance();
        let mut value = String::new();
        let mut valid = true;
        while let Some(ch) = self.cursor.peek() {
            if ch == quote {
                self.cursor.advance();
                return self.token(if valid { "STRING" } else { "ILLEGAL" }, start, Some(value));
            }
            if ch == '\r' || ch == '\n' {
                self.error(
                    "MZL002",
                    "unclosed string before newline",
                    start,
                    "close the quote or use a backtick raw string for multiline text",
                );
                return self.token("ILLEGAL", start, Some(value));
            }
            if ch == '\\' {
                let escape_start = self.cursor.position();
                self.cursor.advance();
                match self.escape(escape_start) {
                    Some(decoded) => value.push(decoded),
                    None => valid = false,
                }
            } else {
                value.push(ch);
                self.cursor.advance();
            }
            if self.diagnostics.len() >= self.options.max_diagnostics {
                // Bounded work remains linear in the rest of the input.
                // The scanner will stop after this token, avoiding allocations
                // for an unbounded stream of diagnostics.
                self.error(
                    "MZL003",
                    "string diagnostic limit reached",
                    start,
                    "fix invalid escapes before continuing",
                );
                self.cursor
                    .take_while(|c| c != quote && c != '\n' && c != '\r');
                if self.cursor.peek() == Some(quote) {
                    self.cursor.advance();
                }
                return self.token("ILLEGAL", start, Some(value));
            }
        }
        self.error(
            "MZL002",
            "unterminated string at end of input",
            start,
            "add the closing quote",
        );
        self.token("ILLEGAL", start, Some(value))
    }

    pub(crate) fn raw_string(&mut self, start: Position) -> Token {
        self.cursor.advance();
        let content_start = self.cursor.position();
        self.cursor.take_while(|c| c != '`');
        let value = self.cursor.slice_from(content_start).to_owned();
        if self.cursor.advance().is_none() {
            self.error(
                "MZL002",
                "unterminated raw string",
                start,
                "add the closing backtick",
            );
            self.token("ILLEGAL", start, Some(value))
        } else {
            self.token("RAW_STRING", start, Some(value))
        }
    }

    fn escape(&mut self, start: Position) -> Option<char> {
        match self.cursor.peek() {
            Some('n') => {
                self.cursor.advance();
                Some('\n')
            }
            Some('r') => {
                self.cursor.advance();
                Some('\r')
            }
            Some('t') => {
                self.cursor.advance();
                Some('\t')
            }
            Some('0') => {
                self.cursor.advance();
                Some('\0')
            }
            Some('b') => {
                self.cursor.advance();
                Some('\u{0008}')
            }
            Some('f') => {
                self.cursor.advance();
                Some('\u{000c}')
            }
            Some('\\') => {
                self.cursor.advance();
                Some('\\')
            }
            Some('"') => {
                self.cursor.advance();
                Some('"')
            }
            Some('\'') => {
                self.cursor.advance();
                Some('\'')
            }
            Some('x') => {
                self.cursor.advance();
                self.hex_escape(start)
            }
            Some('u') => {
                self.cursor.advance();
                self.unicode_escape(start)
            }
            Some(other) => {
                self.cursor.advance();
                self.error(
                    "MZL003",
                    format!("unknown escape \\{other}"),
                    start,
                    "use n, r, t, 0, b, f, a quote, backslash, xHH, or u{HEX}",
                );
                None
            }
            None => {
                self.error(
                    "MZL003",
                    "incomplete escape at end of input",
                    start,
                    "add the escaped character and close the quote",
                );
                None
            }
        }
    }

    fn hex_escape(&mut self, start: Position) -> Option<char> {
        let mut value = 0u32;
        for _ in 0..2 {
            match self.cursor.peek().and_then(|ch| ch.to_digit(16)) {
                Some(digit) => {
                    self.cursor.advance();
                    value = value * 16 + digit;
                }
                None => {
                    self.error(
                        "MZL003",
                        "hex escape needs exactly two digits",
                        start,
                        "write an escape such as \\x41",
                    );
                    return None;
                }
            }
        }
        char::from_u32(value)
    }

    fn unicode_escape(&mut self, start: Position) -> Option<char> {
        if !self.cursor.consume("{") {
            self.error(
                "MZL003",
                "Unicode escape requires an opening brace",
                start,
                "write \\u{41} or \\u{1F600}",
            );
            return None;
        }
        let mut value = 0u32;
        let mut digits = 0usize;
        while let Some(digit) = self.cursor.peek().and_then(|ch| ch.to_digit(16)) {
            self.cursor.advance();
            digits += 1;
            if digits <= 6 {
                value = value * 16 + digit;
            }
        }
        let closed = self.cursor.consume("}");
        if !closed || digits == 0 || digits > 6 {
            self.error(
                "MZL003",
                "invalid braced Unicode escape",
                start,
                "provide one to six hexadecimal digits followed by }",
            );
            return None;
        }
        match char::from_u32(value) {
            Some(ch) => Some(ch),
            None => {
                self.error(
                    "MZL003",
                    "escape is not a Unicode scalar value",
                    start,
                    "surrogates and values above U+10FFFF are invalid",
                );
                None
            }
        }
    }
}
