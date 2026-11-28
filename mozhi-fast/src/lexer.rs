// Lexer for the Mozhi bytecode VM.
use crate::token::Tok;

pub struct Lexer {
    input: Vec<u8>,
    pos: usize,
    ch: u8,
}

impl Lexer {
    pub fn new(input: &str) -> Self {
        let input = input.as_bytes().to_vec();
        let mut l = Lexer { input, pos: 0, ch: 0 };
        l.read_char();
        l
    }

    fn read_char(&mut self) {
        if self.pos >= self.input.len() {
            self.ch = 0; // EOF
        } else {
            self.ch = self.input[self.pos];
        }
        self.pos += 1;
    }

    fn peek(&self) -> u8 {
        if self.pos >= self.input.len() { 0 } else { self.input[self.pos] }
    }

    fn skip_whitespace(&mut self) {
        loop {
            match self.ch {
                b' ' | b'\t' | b'\r' | b'\n' => self.read_char(),
                b'#' => {
                    // line comment
                    while self.ch != b'\n' && self.ch != 0 { self.read_char(); }
                }
                b'/' if self.peek() == b'/' => {
                    self.read_char(); self.read_char();
                    while self.ch != b'\n' && self.ch != 0 { self.read_char(); }
                }
                _ => break,
            }
        }
    }

    fn read_ident(&mut self) -> String {
        let start = self.pos - 2;
        while self.ch.is_ascii_alphanumeric() || self.ch == b'_' {
            self.read_char();
        }
        String::from_utf8_lossy(&self.input[start..self.pos - 1]).to_string()
    }

    fn read_number(&mut self) -> Tok {
        let start = self.pos - 2;
        let mut is_float = false;
        while self.ch.is_ascii_digit() || self.ch == b'.' {
            if self.ch == b'.' {
                // Don't consume if it's a method/field dot (e.g. `a.len`).
                // Handle by checking next char is a digit.
                if !self.peek().is_ascii_digit() { break; }
                is_float = true;
            }
            self.read_char();
        }
        // exponent
        if self.ch == b'e' || self.ch == b'E' {
            let next = self.peek();
            if next.is_ascii_digit() || next == b'-' || next == b'+' {
                is_float = true;
                self.read_char();
                if self.ch == b'-' || self.ch == b'+' { self.read_char(); }
                while self.ch.is_ascii_digit() { self.read_char(); }
            }
        }
        let text = String::from_utf8_lossy(&self.input[start..self.pos - 1]).to_string();
        if is_float {
            Tok::Float(text.parse().unwrap_or(0.0))
        } else {
            text.parse::<i64>().map(Tok::Int).unwrap_or(Tok::Illegal)
        }
    }

    fn read_string(&mut self) -> Tok {
        // ch is already the first char after the opening quote
        // (next_token advanced past the quote)
        let mut out = String::new();
        loop {
            match self.ch {
                0 => break,
                b'"' => { self.read_char(); break; }
                b'\\' => {
                    self.read_char();
                    match self.ch {
                        b'n' => out.push('\n'),
                        b't' => out.push('\t'),
                        b'r' => out.push('\r'),
                        b'0' => out.push('\0'),
                        b'\\' => out.push('\\'),
                        b'"' => out.push('"'),
                        b'\'' => out.push('\''),
                        c => { out.push('\\'); out.push(c as char); }
                    }
                    self.read_char();
                }
                c => { out.push(c as char); self.read_char(); }
            }
        }
        Tok::Str(out)
    }

    pub fn next_token(&mut self) -> Tok {
        self.skip_whitespace();
        let c = self.ch;
        if c == 0 { return Tok::Eof; }
        self.read_char();
        match c {
            b'=' => {
                if self.ch == b'=' { self.read_char(); Tok::Eq }
                else if self.ch == b'>' { self.read_char(); Tok::FatArrow }
                else { Tok::Assign }
            }
            b'+' => { if self.ch == b'=' { self.read_char(); Tok::PlusAssign } else { Tok::Plus } }
            b'-' => {
                if self.ch == b'=' { self.read_char(); Tok::MinusAssign }
                else if self.ch == b'>' { self.read_char(); Tok::Arrow }
                else { Tok::Minus }
            }
            b'*' => {
                if self.ch == b'=' { self.read_char(); Tok::StarAssign }
                else if self.ch == b'*' { self.read_char(); Tok::Power }
                else { Tok::Star }
            }
            b'/' => { if self.ch == b'=' { self.read_char(); Tok::SlashAssign } else { Tok::Slash } }
            b'%' => { if self.ch == b'=' { self.read_char(); Tok::ModAssign } else { Tok::Mod } }
            b'!' => { if self.ch == b'=' { self.read_char(); Tok::Ne } else { Tok::Bang } }
            b'<' => { if self.ch == b'=' { self.read_char(); Tok::Le } else { Tok::Lt } }
            b'>' => { if self.ch == b'=' { self.read_char(); Tok::Ge } else { Tok::Gt } }
            b'&' => { if self.ch == b'&' { self.read_char(); Tok::And } else { Tok::Illegal } }
            b'|' => { if self.ch == b'|' { self.read_char(); Tok::Or } else { Tok::Illegal } }
            b',' => Tok::Comma,
            b';' => Tok::Semicolon,
            b':' => { if self.ch == b':' { self.read_char(); Tok::ColonColon } else { Tok::Colon } }
            b'.' => Tok::Dot,
            b'(' => Tok::LParen,
            b')' => Tok::RParen,
            b'{' => Tok::LBrace,
            b'}' => Tok::RBrace,
            b'[' => Tok::LBracket,
            b']' => Tok::RBracket,
            b'"' | b'\'' => self.read_string(),
            c if c.is_ascii_digit() => self.read_number(),
            c if c.is_ascii_alphabetic() || c == b'_' => {
                let s = self.read_ident();
                keyword(&s).unwrap_or(Tok::Ident(s))
            }
            _ => Tok::Illegal,
        }
    }
}

fn keyword(s: &str) -> Option<Tok> {
    Some(match s {
        "let" | "var" => Tok::Let,
        "const" => Tok::Const,
        "fn" => Tok::Fn,
        "if" => Tok::If,
        "else" => Tok::Else,
        "match" => Tok::Match,
        "while" => Tok::While,
        "for" => Tok::For,
        "in" => Tok::In,
        "from" => Tok::From,
        "break" => Tok::Break,
        "continue" => Tok::Continue,
        "return" => Tok::Return,
        "import" => Tok::Import,
        "public" => Tok::Public,
        "private" => Tok::Private,
        "struct" => Tok::Struct,
        "enum" => Tok::Enum,
        "trait" => Tok::Trait,
        "impl" => Tok::Impl,
        "async" => Tok::Async,
        "await" => Tok::Await,
        "try" => Tok::Try,
        "catch" => Tok::Catch,
        "throw" => Tok::Throw,
        "defer" => Tok::Defer,
        "true" => Tok::True,
        "false" => Tok::False,
        "null" => Tok::Null,
        "and" => Tok::And,
        "or" => Tok::Or,
        "not" => Tok::Bang,
        _ => return None,
    })
}
