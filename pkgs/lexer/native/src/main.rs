use mozhi_lexer::{json, tokenize, Options};
use std::env;
use std::fs::File;
use std::io::{self, BufWriter, Read, Write};
use std::process::ExitCode;

const MAX_INPUT: usize = 64 * 1024 * 1024;
const HELP: &str = "mozhi-lexer — native source-tooling lexer

Usage: mozhi-lexer [OPTIONS] [FILE|-]

Input defaults to UTF-8 stdin. Input is never evaluated or executed.

Options:
  --file PATH             Read PATH (use for names beginning with a dash)
  --format FORMAT         json (default), ndjson, or table
  --json                  Alias for --format json
  --trivia                Retain whitespace, comments and an initial BOM
  --check                 Only validate; emit diagnostics to stderr
  --stats                 Emit a JSON summary on stderr
  --max-input-bytes N     Input limit (default 16777216; maximum 67108864)
  --max-tokens N          Token limit excluding EOF (default 250000)
  --max-diagnostics N     Diagnostic limit (default 100)
  --max-comment-depth N   Nested-comment limit (default 256)
  --version               Show version and target architecture
  --help                  Show this help
  --                      Treat subsequent argument as a filename

Exit codes: 0 valid input; 1 lexical errors/limits; 2 usage, UTF-8 or I/O errors.
Positions: 0-based byte offsets, 1-based Unicode scalar line/columns.
This is an independent tooling profile, not a replacement compiler or parser.
";

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Format {
    Json,
    Ndjson,
    Table,
}

#[derive(Debug)]
struct Arguments {
    source: Option<String>,
    help: bool,
    version: bool,
    format: Format,
    check: bool,
    stats: bool,
    max_input: usize,
    options: Options,
}

impl Default for Arguments {
    fn default() -> Self {
        Self {
            source: None,
            help: false,
            version: false,
            format: Format::Json,
            check: false,
            stats: false,
            max_input: 16 * 1024 * 1024,
            options: Options::default(),
        }
    }
}

fn next_value(args: &mut impl Iterator<Item = String>, flag: &str) -> Result<String, String> {
    args.next()
        .ok_or_else(|| format!("{flag} requires a value"))
}

fn limit(text: &str, flag: &str, maximum: usize) -> Result<usize, String> {
    if text.is_empty() || !text.bytes().all(|ch| ch.is_ascii_digit()) {
        return Err(format!("{flag} requires a positive decimal integer"));
    }
    let value: usize = text.parse().map_err(|_| format!("{flag} is too large"))?;
    if value == 0 || value > maximum {
        return Err(format!("{flag} must be between 1 and {maximum}"));
    }
    Ok(value)
}

fn set_source(args: &mut Arguments, value: String) -> Result<(), String> {
    if args.source.is_some() {
        return Err("only one input file is supported per invocation".to_owned());
    }
    args.source = Some(value);
    Ok(())
}

fn parse_arguments(arguments: impl IntoIterator<Item = String>) -> Result<Arguments, String> {
    let mut parsed = Arguments::default();
    let mut args = arguments.into_iter();
    let mut positional = false;
    while let Some(arg) = args.next() {
        if positional {
            set_source(&mut parsed, arg)?;
            continue;
        }
        match arg.as_str() {
            "--" => positional = true,
            "--help" => parsed.help = true,
            "--version" => parsed.version = true,
            "--file" => set_source(&mut parsed, next_value(&mut args, "--file")?)?,
            "--json" => parsed.format = Format::Json,
            "--trivia" => parsed.options.include_trivia = true,
            "--check" => parsed.check = true,
            "--stats" => parsed.stats = true,
            "--format" => {
                let value = next_value(&mut args, "--format")?;
                parsed.format = match value.as_str() {
                    "json" => Format::Json,
                    "ndjson" => Format::Ndjson,
                    "table" => Format::Table,
                    _ => return Err("--format must be json, ndjson, or table".to_owned()),
                };
            }
            "--max-input-bytes" => {
                let value = next_value(&mut args, &arg)?;
                parsed.max_input = limit(&value, &arg, MAX_INPUT)?;
            }
            "--max-tokens" => {
                let value = next_value(&mut args, &arg)?;
                parsed.options.max_tokens = limit(&value, &arg, 2_000_000)?;
            }
            "--max-diagnostics" => {
                let value = next_value(&mut args, &arg)?;
                parsed.options.max_diagnostics = limit(&value, &arg, 10_000)?;
            }
            "--max-comment-depth" => {
                let value = next_value(&mut args, &arg)?;
                parsed.options.max_comment_depth = limit(&value, &arg, 4096)?;
            }
            "-" => set_source(&mut parsed, arg)?,
            value if value.starts_with('-') => return Err(format!("unknown option: {value}")),
            _ => set_source(&mut parsed, arg)?,
        }
    }
    Ok(parsed)
}

fn read_limited(reader: impl Read, maximum: usize) -> Result<String, String> {
    let mut bytes = Vec::new();
    reader
        .take((maximum as u64) + 1)
        .read_to_end(&mut bytes)
        .map_err(|error| format!("could not read input: {error}"))?;
    if bytes.len() > maximum {
        return Err(format!("input exceeds {maximum} bytes"));
    }
    String::from_utf8(bytes).map_err(|error| {
        format!(
            "input is not UTF-8 at byte {}",
            error.utf8_error().valid_up_to()
        )
    })
}

fn execute(args: Arguments) -> Result<u8, String> {
    let source_name = args.source.as_deref().unwrap_or("-");
    let source = if source_name == "-" {
        read_limited(io::stdin().lock(), args.max_input)?
    } else {
        let file = File::open(source_name)
            .map_err(|error| format!("cannot open {source_name:?}: {error}"))?;
        read_limited(file, args.max_input)?
    };
    let result = tokenize(&source, args.options).map_err(str::to_owned)?;
    let stdout = io::stdout();
    let stderr = io::stderr();
    let mut output = BufWriter::new(stdout.lock());
    let mut errors = BufWriter::new(stderr.lock());
    if args.check || args.format == Format::Table {
        for item in &result.diagnostics {
            writeln!(errors, "{}:{}", source_name.escape_default(), item)
                .map_err(|e| e.to_string())?;
            writeln!(errors, "  help: {}", item.help).map_err(|e| e.to_string())?;
        }
    }
    if args.stats {
        writeln!(errors, "{}", json::summary(&result)).map_err(|e| e.to_string())?;
    }
    errors.flush().map_err(|e| e.to_string())?;
    if !args.check {
        let written = match args.format {
            Format::Json => json::document(&mut output, source_name, &result),
            Format::Ndjson => json::ndjson(&mut output, source_name, &result),
            Format::Table => json::table(&mut output, &result),
        }
        .and_then(|_| output.flush());
        if let Err(error) = written {
            if error.kind() == io::ErrorKind::BrokenPipe {
                return Ok(if result.success() { 0 } else { 1 });
            }
            return Err(format!("could not write output: {error}"));
        }
    }
    Ok(if result.success() { 0 } else { 1 })
}

fn main() -> ExitCode {
    // os::args would panic for a non-UTF-8 filename; report a usage error instead.
    let args: Result<Vec<String>, _> = env::args_os().skip(1).map(|s| s.into_string()).collect();
    let args = match args {
        Ok(args) => args,
        Err(_) => {
            eprintln!("mozhi-lexer: arguments must be UTF-8");
            return ExitCode::from(2);
        }
    };
    let parsed = match parse_arguments(args) {
        Ok(parsed) => parsed,
        Err(message) => {
            eprintln!("mozhi-lexer: {}", message.escape_default());
            return ExitCode::from(2);
        }
    };
    if parsed.help {
        print!("{HELP}");
        return ExitCode::SUCCESS;
    }
    if parsed.version {
        println!(
            "mozhi-lexer {} {}-{}",
            env!("CARGO_PKG_VERSION"),
            env::consts::OS,
            env::consts::ARCH
        );
        return ExitCode::SUCCESS;
    }
    match execute(parsed) {
        Ok(code) => ExitCode::from(code),
        Err(message) => {
            eprintln!("mozhi-lexer: {}", message.escape_default());
            ExitCode::from(2)
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn parse(args: &[&str]) -> Result<Arguments, String> {
        parse_arguments(args.iter().map(|s| (*s).to_owned()))
    }

    #[test]
    fn defaults_read_stdin_as_json() {
        let args = parse(&[]).unwrap();
        assert_eq!(args.source, None);
        assert_eq!(args.format, Format::Json);
        assert!(!args.check);
    }

    #[test]
    fn explicit_file_and_limits() {
        let args = parse(&["--file", "-file.mz", "--max-tokens", "5", "--trivia"]).unwrap();
        assert_eq!(args.source.as_deref(), Some("-file.mz"));
        assert_eq!(args.options.max_tokens, 5);
        assert!(args.options.include_trivia);
    }

    #[test]
    fn double_dash_allows_option_like_filename() {
        assert_eq!(
            parse(&["--", "--file"]).unwrap().source.as_deref(),
            Some("--file")
        );
    }

    #[test]
    fn bad_options_are_errors() {
        for args in [
            vec!["--format", "xml"],
            vec!["--format"],
            vec!["--unknown"],
            vec!["one", "two"],
            vec!["--max-tokens", "0"],
            vec!["--max-tokens", "-1"],
            vec!["--max-tokens", "2.0"],
            vec!["--max-input-bytes", "67108865"],
            vec!["--max-diagnostics", "10001"],
        ] {
            assert!(parse(&args).is_err(), "{args:?}");
        }
    }

    #[test]
    fn reader_rejects_invalid_utf8_and_oversize() {
        assert!(read_limited(&b"abcd"[..], 3).is_err());
        assert!(read_limited(&b"\xff"[..], 8).is_err());
        assert_eq!(read_limited(&b"abc"[..], 3).unwrap(), "abc");
    }
}
