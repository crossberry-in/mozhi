use mozhi_lexer::{json, tokenize, Lexer, Options};

fn scan(source: &str) -> mozhi_lexer::Lexed {
    tokenize(source, Options::default()).unwrap()
}

fn kinds(source: &str) -> Vec<&'static str> {
    scan(source).tokens.iter().map(|t| t.kind).collect()
}

#[test]
fn empty_input_has_single_zero_length_eof() {
    let output = scan("");
    assert!(output.success());
    assert_eq!(output.tokens.len(), 1);
    assert_eq!(output.tokens[0].kind, "EOF");
    assert!(output.tokens[0].span.is_empty());
    assert_eq!(output.tokens[0].span.start.line, 1);
    assert_eq!(output.tokens[0].span.start.column, 1);
}

#[test]
fn keywords_and_identifiers() {
    assert_eq!(
        kinds("let alpha = true and not false"),
        ["CONST", "IDENT", "ASSIGN", "TRUE", "AND", "BANG", "FALSE", "EOF"]
    );
    assert_eq!(
        kinds("constant iffy _fn async2 fn func"),
        ["IDENT", "IDENT", "IDENT", "IDENT", "FN", "FN", "EOF"]
    );
    let words = "if else match while for in break continue return import public private struct enum trait impl async await try catch throw defer null or const";
    assert!(scan(words).tokens.iter().all(|t| t.kind != "IDENT"));
}

#[test]
fn operators_use_longest_match() {
    assert_eq!(
        kinds("... ** *= * :: : ?. ?? -> => == = != ! <= < >= >"),
        [
            "ELLIPSIS",
            "POWER",
            "ASTERISK_ASSIGN",
            "ASTERISK",
            "COLON_COLON",
            "COLON",
            "QUERY_DOT",
            "QUERY_QUERY",
            "ARROW",
            "FATARROW",
            "EQ",
            "ASSIGN",
            "NEQ",
            "BANG",
            "LTE",
            "LT",
            "GTE",
            "GT",
            "EOF"
        ]
    );
    for &(spelling, kind) in mozhi_lexer::model::OPERATORS {
        assert_eq!(kinds(spelling), [kind, "EOF"], "{spelling}");
    }
}

#[test]
fn standard_program() {
    let result = scan("fn twice(n) { return n * 2 }\necho(twice(21))");
    assert!(result.success());
    assert_eq!(result.tokens.first().unwrap().kind, "FN");
    assert_eq!(result.tokens.last().unwrap().kind, "EOF");
    assert_eq!(result.significant_count(), 18);
}

#[test]
fn numbers_preserve_precision_and_strip_separators() {
    let output = scan("0 42 1_000 3.14 6.02e+23 0xff 0B1010 0o77 900719925474099312345");
    assert!(output.success());
    let values: Vec<_> = output
        .tokens
        .iter()
        .filter_map(|t| t.value.as_deref())
        .collect();
    assert_eq!(
        values,
        [
            "0",
            "42",
            "1000",
            "3.14",
            "6.02e+23",
            "0xff",
            "0B1010",
            "0o77",
            "900719925474099312345"
        ]
    );
}

#[test]
fn field_dots_and_spread_are_not_decimal_points() {
    assert_eq!(
        kinds("1.len 1...2 3.5"),
        ["INT", "DOT", "IDENT", "INT", "ELLIPSIS", "INT", "FLOAT", "EOF"]
    );
}

#[test]
fn malformed_numbers_are_single_errors() {
    for source in [
        "0x", "0xGG", "0b102", "0o89", "1__2", "1_", "0x_1", "2e", "2e+", "123abc", "1.0_",
    ] {
        let output = scan(source);
        assert!(!output.success(), "{source}");
        assert!(
            output.diagnostics.iter().any(|d| d.code == "MZL005"),
            "{source}"
        );
    }
}

#[test]
fn valid_strings_decode_escapes_without_executing_interpolation() {
    let output = scan(r#""a\n\r\t\0\b\f\\\"\'\x41\u{1F600}" '${code}'"#);
    assert!(output.success(), "{:?}", output.diagnostics);
    assert_eq!(
        output.tokens[0].value.as_deref(),
        Some("a\n\r\t\0\u{8}\u{c}\\\"'A😀")
    );
    assert_eq!(output.tokens[1].value.as_deref(), Some("${code}"));
}

#[test]
fn invalid_escapes_are_diagnostic_not_panics() {
    for source in [
        r#""\q""#,
        r#""\x0""#,
        r#""\u{}""#,
        r#""\u{D800}""#,
        r#""\u{110000}""#,
        r#""\u{0000041}""#,
        r#""\u0041""#,
    ] {
        let output = scan(source);
        assert!(!output.success(), "{source}");
        assert_eq!(output.tokens[0].kind, "ILLEGAL");
        assert!(output.diagnostics.iter().any(|d| d.code == "MZL003"));
    }
}

#[test]
fn unterminated_strings_recover_at_newline() {
    let output = scan("\"oops\nlet next = 2");
    assert_eq!(output.diagnostics[0].code, "MZL002");
    assert_eq!(output.tokens[1].kind, "CONST");
    assert_eq!(output.tokens[1].span.start.line, 2);
    assert!(!scan("\"oops").success());
    assert!(!scan("\"end\\").success());
}

#[test]
fn raw_strings_preserve_backslashes_and_newlines() {
    let output = scan("`hello\\n\nதமிழ்`");
    assert!(output.success());
    assert_eq!(output.tokens[0].kind, "RAW_STRING");
    assert_eq!(output.tokens[0].value.as_deref(), Some("hello\\n\nதமிழ்"));
    assert!(!scan("`oops").success());
}

#[test]
fn comments_nest_and_line_comments_stop_at_cr_or_lf() {
    assert_eq!(
        kinds("# one\r// two\r\n/* outer /* inner */ ok */let"),
        ["CONST", "EOF"]
    );
    assert_eq!(scan("/* no end").diagnostics[0].code, "MZL004");
    let options = Options {
        max_comment_depth: 1,
        ..Options::default()
    };
    let output = tokenize("/* /* */ */ let", options).unwrap();
    assert_eq!(output.diagnostics[0].code, "MZL007");
    assert_eq!(output.tokens[1].kind, "CONST");
}

#[test]
fn crlf_and_unicode_scalar_columns_are_consistent() {
    let output = scan("α = 1\r\nதமிழ் = 2\rnext");
    assert!(output.success(), "{:?}", output.diagnostics);
    assert_eq!(output.tokens[0].span.end.offset, 2);
    assert_eq!(output.tokens[1].span.start.column, 3);
    assert_eq!(output.tokens[3].span.start.line, 2);
    assert_eq!(output.tokens[3].lexeme, "தமிழ்");
    assert_eq!(output.tokens[4].span.start.column, 7);
    assert_eq!(output.tokens[6].span.start.line, 3);
}

#[test]
fn nul_is_illegal_not_eof_and_scan_continues() {
    let output = scan("let\0next");
    assert_eq!(
        output.tokens.iter().map(|t| t.kind).collect::<Vec<_>>(),
        ["CONST", "ILLEGAL", "IDENT", "EOF"]
    );
    assert_eq!(output.diagnostics[0].code, "MZL001");
}

#[test]
fn trivia_reconstructs_original_bytes() {
    let source = "\u{feff}let α = 'x' # c\r\n/* nested /* ok */ */\t42";
    let output = tokenize(
        source,
        Options {
            include_trivia: true,
            ..Options::default()
        },
    )
    .unwrap();
    assert!(output.success());
    let reconstructed: String = output.tokens.iter().map(|t| t.lexeme.as_str()).collect();
    assert_eq!(reconstructed, source);
    assert_eq!(output.tokens[0].kind, "BOM");
}

#[test]
fn bom_only_allowed_at_beginning() {
    assert_eq!(kinds("\u{feff}let"), ["CONST", "EOF"]);
    assert!(!scan("let\u{feff}x").success());
}

#[test]
fn token_limit_is_explicit_and_eof_marks_stop_position() {
    let output = tokenize(
        "a b c",
        Options {
            max_tokens: 2,
            ..Options::default()
        },
    )
    .unwrap();
    assert!(output.truncated);
    assert!(!output.success());
    assert_eq!(output.tokens.len(), 3);
    assert_eq!(output.tokens.last().unwrap().kind, "EOF");
    assert_eq!(output.diagnostics[0].code, "MZL008");
}

#[test]
fn diagnostic_limit_is_bounded() {
    let output = tokenize(
        "@ @ @ @ @",
        Options {
            max_diagnostics: 2,
            ..Options::default()
        },
    )
    .unwrap();
    assert_eq!(output.diagnostics.len(), 2);
    assert!(output.truncated);
    assert_eq!(output.tokens.last().unwrap().kind, "EOF");
}

#[test]
fn bad_options_return_errors_and_direct_constructor_is_safe() {
    let options = Options {
        max_tokens: 0,
        ..Options::default()
    };
    assert!(tokenize("a", options).is_err());
    assert!(Lexer::new("a", options).scan().truncated);
    assert!(tokenize(
        "",
        Options {
            max_diagnostics: 0,
            ..Options::default()
        }
    )
    .is_err());
    assert!(tokenize(
        "",
        Options {
            max_comment_depth: 0,
            ..Options::default()
        }
    )
    .is_err());
}

#[test]
fn output_encoders_escape_controls_and_preserve_unicode() {
    assert_eq!(
        json::string("\"\\\n\r\t\0α\u{2028}"),
        "\"\\\"\\\\\\n\\r\\t\\u0000α\\u2028\""
    );
    let output = scan("let a = 1");
    let mut document = Vec::new();
    json::document(&mut document, "input.mz", &output).unwrap();
    assert!(String::from_utf8(document)
        .unwrap()
        .contains("\"schema_version\":1"));
    let mut records = Vec::new();
    json::ndjson(&mut records, "-", &output).unwrap();
    assert_eq!(
        String::from_utf8(records).unwrap().lines().count(),
        output.tokens.len() + 2
    );
}

#[test]
fn literal_and_span_helpers() {
    let output = scan("true 42 \"x\" @");
    assert!(output.tokens[0].is_literal());
    assert!(output.tokens[1].is_literal());
    assert!(output.tokens[2].is_literal());
    assert!(output.tokens[3].is_error());
    assert_eq!(output.tokens[2].span.byte_len(), 3);
    assert!(output.tokens.last().unwrap().span.is_empty());
}

#[test]
fn deterministic_corpus_never_loses_progress_or_span_boundaries() {
    let alphabet = [
        'a', '0', '_', '"', '\'', '`', '\\', '/', '*', '#', ' ', '\r', '\n', 'α', 'ழ', '\0', '@',
        'e', '.', '{', '}',
    ];
    let mut state = 0x1234_5678u64;
    for size in 0..512 {
        let mut source = String::new();
        for _ in 0..size {
            state = state.wrapping_mul(6364136223846793005).wrapping_add(1);
            source.push(alphabet[(state >> 32) as usize % alphabet.len()]);
        }
        let output = tokenize(
            &source,
            Options {
                include_trivia: true,
                ..Options::default()
            },
        )
        .unwrap();
        let mut offset = 0;
        for token in &output.tokens {
            assert_eq!(token.span.start.offset, offset);
            assert!(source.is_char_boundary(token.span.start.offset));
            assert!(source.is_char_boundary(token.span.end.offset));
            assert_eq!(
                &source[token.span.start.offset..token.span.end.offset],
                token.lexeme
            );
            offset = token.span.end.offset;
        }
        if !output.truncated {
            assert_eq!(offset, source.len());
        }
        assert_eq!(output.tokens.last().unwrap().kind, "EOF");
    }
}

#[test]
fn ignored_trailing_trivia_does_not_exhaust_token_limit() {
    let output = tokenize(
        "a /* trailing */ \n",
        Options {
            max_tokens: 1,
            ..Options::default()
        },
    )
    .unwrap();
    assert!(output.success());
    assert_eq!(output.tokens.len(), 2);
    assert_eq!(
        output.tokens[1].span.start.offset,
        "a /* trailing */ \n".len()
    );
}
