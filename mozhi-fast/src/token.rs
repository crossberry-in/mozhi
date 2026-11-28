// Token types for the Mozhi bytecode VM.
#[derive(Debug, Clone, PartialEq)]
pub enum Tok {
    Eof,
    Illegal,
    // literals
    Ident(String),
    Int(i64),
    Float(f64),
    Str(String),
    // assignment
    Assign, PlusAssign, MinusAssign, StarAssign, SlashAssign, ModAssign,
    // arithmetic
    Plus, Minus, Bang, Star, Slash, Mod, Power,
    // comparison
    Lt, Gt, Le, Ge, Eq, Ne,
    // logical
    And, Or,
    // delimiters
    Comma, Semicolon, Colon, ColonColon, Dot, Arrow, FatArrow,
    // brackets
    LParen, RParen, LBrace, RBrace, LBracket, RBracket,
    // keywords
    Let, Const, Fn, If, Else, Match, While, For, In, From, Break, Continue, Return,
    Import, Public, Private, Struct, Enum, Trait, Impl, Async, Await,
    Try, Catch, Throw, Defer, True, False, Null,
}
