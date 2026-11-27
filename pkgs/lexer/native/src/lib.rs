//! Independent source-tooling lexer. This does not replace the runtime lexer.
mod cursor;
pub mod json;
pub mod model;
mod numbers;
mod scanner;
mod strings;
pub use model::{Diagnostic, Lexed, Options, Position, Span, Token};
pub use scanner::Lexer;

pub fn tokenize(source: &str, options: Options) -> Result<Lexed, &'static str> {
    Ok(Lexer::new(source, options.validate()?).scan())
}
