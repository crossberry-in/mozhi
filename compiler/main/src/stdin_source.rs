//! Bounded source-only stdin input. Never opens a path or creates a source file.
use mozhi_mir::Module;
use std::io::Read;

// Keep in sync with the frontend's accepted source budget; the lexer also
// enforces token, nesting, literal and MIR budgets independently of this limit.
const MAX_SOURCE: usize = mozhi_frontend::MAX_SOURCE;

pub fn compile(reader: impl Read) -> Result<Module, String> {
    let bytes = read(reader)?;
    let source = std::str::from_utf8(&bytes).map_err(|error| {
        let prefix = std::str::from_utf8(&bytes[..error.valid_up_to()]).unwrap_or("");
        let (line, column) = position(prefix, prefix.len());
        format!("SRC001: <stdin>:{line}:{column}: invalid UTF-8 source")
    })?;
    mozhi_frontend::compile(source).map_err(|error| diagnostic(source, &error))
}

fn read(reader: impl Read) -> Result<Vec<u8>, String> {
    let mut bytes = Vec::new();
    reader
        .take(MAX_SOURCE as u64 + 1)
        .read_to_end(&mut bytes)
        // Do not render OS error payloads: input providers could include secrets.
        .map_err(|_| "CLI001: <stdin>: failed to read source".to_string())?;
    if bytes.len() > MAX_SOURCE {
        return Err(format!(
            "CLI001: <stdin>: source budget exceeded (maximum {MAX_SOURCE} bytes)"
        ));
    }
    Ok(bytes)
}

fn position(source: &str, byte: usize) -> (usize, usize) {
    let mut end = byte.min(source.len());
    // Lexer byte offsets may point inside a UTF-8 identifier it cannot accept.
    while !source.is_char_boundary(end) {
        end -= 1;
    }
    let before = &source[..end];
    let line = before.bytes().filter(|b| *b == b'\n').count() + 1;
    let column = before.rsplit('\n').next().unwrap_or("").chars().count() + 1;
    (line, column)
}

fn diagnostic(source: &str, error: &str) -> String {
    // Preserve existing diagnostic codes and byte offsets. Only lexical/parser
    // diagnostics have a source offset today; do not invent spans for lowering.
    if let Some(byte) = error
        .strip_prefix("SRC001 at byte ")
        .and_then(|s| s.split(':').next())
        .and_then(|s| s.parse::<usize>().ok())
    {
        let (line, column) = position(source, byte);
        format!("<stdin>:{line}:{column}: {error}")
    } else {
        format!("<stdin>: {error}")
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::{self, ErrorKind};

    struct Broken;
    impl Read for Broken {
        fn read(&mut self, _: &mut [u8]) -> io::Result<usize> {
            Err(io::Error::new(ErrorKind::Other, "PRIVATE_INPUT_MARKER"))
        }
    }

    struct InterruptOnce(bool);
    impl Read for InterruptOnce {
        fn read(&mut self, _: &mut [u8]) -> io::Result<usize> {
            if !self.0 {
                self.0 = true;
                Err(ErrorKind::Interrupted.into())
            } else {
                Ok(0)
            }
        }
    }

    #[test]
    fn input_error_is_bounded_and_redacted() {
        let error = compile(Broken).unwrap_err();
        assert_eq!(error, "CLI001: <stdin>: failed to read source");
        assert!(!error.contains("PRIVATE_INPUT_MARKER"));
    }

    #[test]
    fn empty_and_interrupted_input_compile() {
        compile(&b""[..]).unwrap().verify().unwrap();
        compile(InterruptOnce(false)).unwrap().verify().unwrap();
    }

    #[test]
    fn exact_size_limit_and_one_byte_over() {
        let at_limit = vec![b' '; MAX_SOURCE];
        compile(at_limit.as_slice()).unwrap();
        let too_large = vec![b' '; MAX_SOURCE + 1];
        assert!(compile(too_large.as_slice())
            .unwrap_err()
            .contains("source budget exceeded"));
    }

    #[test]
    fn invalid_utf8_reports_valid_prefix_position() {
        let error = compile(&b"# UTF-8\n\xff"[..]).unwrap_err();
        assert_eq!(error, "SRC001: <stdin>:2:1: invalid UTF-8 source");
    }

    #[test]
    fn source_locations_count_unicode_characters() {
        let source = "echo(\"தமிழ்\")\n  @";
        let byte = source.find('@').unwrap();
        assert!(diagnostic(source, &format!("SRC001 at byte {byte}: unexpected byte"))
            .starts_with("<stdin>:2:3:"));
        assert_eq!(position("é@", 2), (1, 2));
        assert_eq!(position("é@", 1), (1, 1));
        assert_eq!(
            diagnostic(source, "SRC002: unknown variable"),
            "<stdin>: SRC002: unknown variable"
        );
    }

    #[test]
    fn stdin_is_source_never_an_mzx_auto_detector() {
        assert!(compile(&b"MZX\0untrusted payload"[..]).is_err());
    }
}
