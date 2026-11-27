use crate::model::Position;

/// UTF-8 cursor with no sentinel byte: embedded NUL is not end-of-file.
pub(crate) struct Cursor<'a> {
    source: &'a str,
    offset: usize,
    line: usize,
    column: usize,
    previous_cr: bool,
}

impl<'a> Cursor<'a> {
    pub fn new(source: &'a str) -> Self {
        Self {
            source,
            offset: 0,
            line: 1,
            column: 1,
            previous_cr: false,
        }
    }

    pub fn position(&self) -> Position {
        Position {
            offset: self.offset,
            line: self.line,
            column: self.column,
        }
    }

    pub fn remaining(&self) -> &'a str {
        &self.source[self.offset..]
    }

    pub fn peek(&self) -> Option<char> {
        self.remaining().chars().next()
    }

    pub fn peek_second(&self) -> Option<char> {
        self.remaining().chars().nth(1)
    }

    pub fn starts_with(&self, pattern: &str) -> bool {
        self.remaining().starts_with(pattern)
    }

    pub fn at_end(&self) -> bool {
        self.offset == self.source.len()
    }

    pub fn slice_from(&self, start: Position) -> &'a str {
        &self.source[start.offset..self.offset]
    }

    pub fn advance(&mut self) -> Option<char> {
        let ch = self.peek()?;
        self.offset += ch.len_utf8();
        match ch {
            '\r' => {
                self.line += 1;
                self.column = 1;
                self.previous_cr = true;
            }
            '\n' => {
                if !self.previous_cr {
                    self.line += 1;
                }
                self.column = 1;
                self.previous_cr = false;
            }
            _ => {
                self.column += 1;
                self.previous_cr = false;
            }
        }
        Some(ch)
    }

    pub fn consume(&mut self, pattern: &str) -> bool {
        if !self.starts_with(pattern) {
            return false;
        }
        for _ in pattern.chars() {
            self.advance();
        }
        true
    }

    pub fn take_while(&mut self, mut predicate: impl FnMut(char) -> bool) {
        while let Some(ch) = self.peek() {
            if !predicate(ch) {
                break;
            }
            self.advance();
        }
    }
}
