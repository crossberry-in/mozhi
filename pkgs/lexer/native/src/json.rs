//! Small deterministic JSON encoder; source text is always escaped, never spliced.
use crate::model::{Diagnostic, Lexed, Position, Span, Token};
use std::fmt::Write;
use std::io::{self, Write as IoWrite};

pub fn string(value: &str) -> String {
    let mut output = String::with_capacity(value.len() + 2);
    output.push('"');
    for ch in value.chars() {
        match ch {
            '"' => output.push_str("\\\""),
            '\\' => output.push_str("\\\\"),
            '\n' => output.push_str("\\n"),
            '\r' => output.push_str("\\r"),
            '\t' => output.push_str("\\t"),
            '\u{0008}' => output.push_str("\\b"),
            '\u{000c}' => output.push_str("\\f"),
            '\u{2028}' => output.push_str("\\u2028"),
            '\u{2029}' => output.push_str("\\u2029"),
            c if (c as u32) < 0x20 => {
                write!(output, "\\u{:04x}", c as u32).expect("writing to String cannot fail");
            }
            c => output.push(c),
        }
    }
    output.push('"');
    output
}

pub fn position(value: Position) -> String {
    format!(
        "{{\"offset\":{},\"line\":{},\"column\":{}}}",
        value.offset, value.line, value.column
    )
}

pub fn span(value: Span) -> String {
    format!(
        "{{\"start\":{},\"end\":{}}}",
        position(value.start),
        position(value.end)
    )
}

pub fn token(value: &Token) -> String {
    let decoded = value
        .value
        .as_deref()
        .map(string)
        .unwrap_or_else(|| "null".to_owned());
    format!(
        "{{\"kind\":{},\"lexeme\":{},\"value\":{},\"span\":{}}}",
        string(value.kind),
        string(&value.lexeme),
        decoded,
        span(value.span)
    )
}

pub fn diagnostic(value: &Diagnostic) -> String {
    format!(
        "{{\"severity\":\"error\",\"code\":{},\"message\":{},\"span\":{},\"help\":{}}}",
        string(value.code),
        string(&value.message),
        span(value.span),
        string(value.help)
    )
}

pub fn summary(value: &Lexed) -> String {
    format!("{{\"success\":{},\"bytes\":{},\"token_count\":{},\"significant_count\":{},\"diagnostic_count\":{},\"truncated\":{}}}",
            value.success(), value.bytes, value.tokens.len(), value.significant_count(),
            value.diagnostics.len(), value.truncated)
}

pub fn document(mut output: impl IoWrite, source_name: &str, value: &Lexed) -> io::Result<()> {
    write!(
        output,
        "{{\"schema_version\":1,\"version\":{},\"source\":{},\"summary\":{},\"tokens\":[",
        string(env!("CARGO_PKG_VERSION")),
        string(source_name),
        summary(value)
    )?;
    for (index, item) in value.tokens.iter().enumerate() {
        if index > 0 {
            output.write_all(b",")?;
        }
        output.write_all(token(item).as_bytes())?;
    }
    output.write_all(b"],\"diagnostics\":[")?;
    for (index, item) in value.diagnostics.iter().enumerate() {
        if index > 0 {
            output.write_all(b",")?;
        }
        output.write_all(diagnostic(item).as_bytes())?;
    }
    output.write_all(b"]}\n")
}

/// Records are emitted in batches: header, tokens, diagnostics, summary.
/// This is a line-delimited output format, not an incremental-input API.
pub fn ndjson(mut output: impl IoWrite, source_name: &str, value: &Lexed) -> io::Result<()> {
    writeln!(
        output,
        "{{\"type\":\"header\",\"schema_version\":1,\"version\":{},\"source\":{}}}",
        string(env!("CARGO_PKG_VERSION")),
        string(source_name)
    )?;
    for item in &value.tokens {
        writeln!(output, "{{\"type\":\"token\",\"token\":{}}}", token(item))?;
    }
    for item in &value.diagnostics {
        writeln!(
            output,
            "{{\"type\":\"diagnostic\",\"diagnostic\":{}}}",
            diagnostic(item)
        )?;
    }
    writeln!(
        output,
        "{{\"type\":\"summary\",\"summary\":{}}}",
        summary(value)
    )
}

pub fn table(mut output: impl IoWrite, value: &Lexed) -> io::Result<()> {
    writeln!(output, "LINE:COL\tBYTES\tKIND\tLEXEME")?;
    for item in &value.tokens {
        writeln!(
            output,
            "{}:{}\t{}..{}\t{}\t{}",
            item.span.start.line,
            item.span.start.column,
            item.span.start.offset,
            item.span.end.offset,
            item.kind,
            string(&item.lexeme)
        )?;
    }
    Ok(())
}
