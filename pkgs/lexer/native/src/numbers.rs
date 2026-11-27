use crate::model::{Position, Token};
use crate::scanner::Lexer;

impl Lexer<'_> {
    pub(crate) fn number(&mut self, start: Position) -> Token {
        let mut base = 10;
        if self.cursor.consume("0x") || self.cursor.consume("0X") {
            base = 16;
        } else if self.cursor.consume("0b") || self.cursor.consume("0B") {
            base = 2;
        } else if self.cursor.consume("0o") || self.cursor.consume("0O") {
            base = 8;
        }
        let mut valid = self.digits(base);
        let mut floating = false;
        if base == 10 {
            if self.cursor.peek() == Some('.')
                && self
                    .cursor
                    .peek_second()
                    .is_some_and(|c| c.is_ascii_digit())
            {
                floating = true;
                self.cursor.advance();
                valid &= self.digits(10);
            }
            if matches!(self.cursor.peek(), Some('e' | 'E')) {
                floating = true;
                self.cursor.advance();
                if matches!(self.cursor.peek(), Some('+' | '-')) {
                    self.cursor.advance();
                }
                valid &= self.digits(10);
            }
        }
        // Invalid base digits and suffixes belong to the offending number,
        // rather than silently becoming an adjacent identifier.
        if self
            .cursor
            .peek()
            .is_some_and(|c| c.is_alphanumeric() || c == '_')
        {
            valid = false;
            self.cursor.take_while(|c| c.is_alphanumeric() || c == '_');
        }
        if !valid {
            self.error(
                "MZL005",
                "malformed numeric literal",
                start,
                "use valid base digits, single separators between digits, and a complete exponent",
            );
            return self.token("ILLEGAL", start, None);
        }
        let value = self.cursor.slice_from(start).replace('_', "");
        // Preserve arbitrary precision spelling; do not round through f64.
        self.token(if floating { "FLOAT" } else { "INT" }, start, Some(value))
    }

    fn digits(&mut self, base: u32) -> bool {
        let mut seen_digit = false;
        let mut previous_separator = false;
        let mut valid = true;
        while let Some(ch) = self.cursor.peek() {
            if ch.is_digit(base) && ch.is_ascii() {
                seen_digit = true;
                previous_separator = false;
                self.cursor.advance();
            } else if ch == '_' {
                if !seen_digit || previous_separator {
                    valid = false;
                }
                previous_separator = true;
                self.cursor.advance();
            } else {
                break;
            }
        }
        valid && seen_digit && !previous_separator
    }
}
