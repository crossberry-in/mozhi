//! Offline docs compiled into the native executable; no runtime path lookup.
pub const TOPICS: &[(&str, &str)] = &[
    ("universal", include_str!("../../../docs/native312/universal.md")),
    ("stdin", include_str!("../../../docs/native311/stdin.md")),
    ("shell", include_str!("../../../docs/native311/shell.md")),
    (
        "arm64-integers",
        include_str!("../../../docs/native311/arm64-integers.md"),
    ),
    (
        "standalone",
        include_str!("../../../docs/native311/standalone.md"),
    ),
    ("index", include_str!("../../../docs/native311/index.md")),
    (
        "getting-started",
        include_str!("../../../docs/native311/getting-started.md"),
    ),
    (
        "language",
        include_str!("../../../docs/native311/language.md"),
    ),
    (
        "variables",
        include_str!("../../../docs/native311/variables.md"),
    ),
    ("types", include_str!("../../../docs/native311/types.md")),
    (
        "functions",
        include_str!("../../../docs/native311/functions.md"),
    ),
    (
        "strings",
        include_str!("../../../docs/native311/strings.md"),
    ),
    (
        "control-flow",
        include_str!("../../../docs/native311/control-flow.md"),
    ),
    ("errors", include_str!("../../../docs/native311/errors.md")),
    ("build", include_str!("../../../docs/native311/build.md")),
    ("run", include_str!("../../../docs/native311/run.md")),
    (
        "install",
        include_str!("../../../docs/native311/install.md"),
    ),
    ("cli", include_str!("../../../docs/native311/cli.md")),
    (
        "compiler",
        include_str!("../../../docs/native311/compiler.md"),
    ),
    ("mir", include_str!("../../../docs/native311/mir.md")),
    ("mzx", include_str!("../../../docs/native311/mzx.md")),
    ("jit", include_str!("../../../docs/native311/jit.md")),
    (
        "runtime",
        include_str!("../../../docs/native311/runtime.md"),
    ),
    ("stdlib", include_str!("../../../docs/native311/stdlib.md")),
    (
        "security",
        include_str!("../../../docs/native311/security.md"),
    ),
    (
        "benchmarking",
        include_str!("../../../docs/native311/benchmarking.md"),
    ),
    (
        "examples",
        include_str!("../../../docs/native311/examples.md"),
    ),
    (
        "troubleshooting",
        include_str!("../../../docs/native311/troubleshooting.md"),
    ),
    (
        "collections",
        include_str!("../../../docs/native311/collections.md"),
    ),
    (
        "modules",
        include_str!("../../../docs/native311/modules.md"),
    ),
    (
        "objects",
        include_str!("../../../docs/native311/objects.md"),
    ),
    (
        "closures",
        include_str!("../../../docs/native311/closures.md"),
    ),
    (
        "generics",
        include_str!("../../../docs/native311/generics.md"),
    ),
    (
        "iterators",
        include_str!("../../../docs/native311/iterators.md"),
    ),
    ("async", include_str!("../../../docs/native311/async.md")),
];
pub fn topic(name: &str) -> Result<&'static str, String> {
    let name = match name {
        "help" => "index",
        "arrays" | "maps" | "tuples" => "collections",
        "unicode" => "strings",
        "exceptions" => "errors",
        "concurrency" => "async",
        "strip" => "standalone",
        "for" | "while" | "if" | "else-if" => "control-flow",
        _ => name,
    };
    TOPICS
        .iter()
        .find(|(key, _)| *key == name)
        .map(|(_, text)| *text)
        .ok_or_else(|| {
            format!(
                "CLI004: unknown help topic '{name}'. Available: {}",
                TOPICS
                    .iter()
                    .map(|(key, _)| *key)
                    .collect::<Vec<_>>()
                    .join(", ")
            )
        })
}
