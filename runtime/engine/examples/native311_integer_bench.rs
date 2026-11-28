//! Phase-1 benchmark worker: retain one Engine, time only Engine::run.
//! Same worker source must be built against before/after backends. Protocol:
//! one setup JSON line, then one JSON result per input line; EOF exits.
use mozhi_engine::{Engine, Limits};
use std::{
    io::{self, BufRead, Write},
    time::Instant,
};
fn main() {
    let args: Vec<String> = std::env::args().collect();
    assert!(
        args.len() == 3 || (args.len() == 4 && args[3] == "--arm64-layout"),
        "workload iterations [--arm64-layout]"
    );
    let workload = args[1].as_str();
    let n: u32 = args[2].parse().unwrap();
    assert!((1..=10_000_000).contains(&n));
    let (body, expected, blocks_per_iteration) = match workload {
        "add" => (
            "x=7 step=3 i=0 while i<n {x=x+step i=i+1} echo(x)",
            format!("{}\n", 7 + 3 * i64::from(n)),
            2,
        ),
        "sub" => (
            "x=7 step=3 i=0 while i<n {x=x-step i=i+1} echo(x)",
            format!("{}\n", 7 - 3 * i64::from(n)),
            2,
        ),
        "mul" => (
            "x=7 step=-1 i=0 while i<n {x=x*step i=i+1} echo(x)",
            format!("{}\n", if n % 2 == 0 { 7 } else { -7 }),
            2,
        ),
        "compare" => (
            "x=0 i=0 while i<n {if i<n {x=x+1} i=i+1} echo(x)",
            format!("{n}\n"),
            4,
        ),
        "lcg" => {
            let mut x = 123456789u32;
            for _ in 0..n {
                x = x.wrapping_mul(1664525).wrapping_add(1013904223);
            }
            (
                "x=123456789 i=0 while i<n {x=(x*1664525+1013904223)%4294967296 i=i+1} echo(x)",
                format!("{x}\n"),
                2,
            )
        }
        _ => panic!("unknown workload"),
    };
    let source = format!("n={n} {body}");
    let start = Instant::now();
    let module = mozhi_frontend::compile(&source).unwrap();
    let bytes = mozhi_mzx::encode(&module).unwrap();
    if args.len() == 4 {
        // Host-side code-size inspection, NOT ARM execution or a timing sample.
        let imports = mozhi_backend_native::Imports {
            binary: [0; 11],
            truthy: 0,
            not: 0,
            neg: 0,
            print: 0,
            call: 0,
            tick: 0,
        };
        let code_bytes: usize = module
            .functions
            .iter()
            .map(|f| {
                mozhi_backend_native::emit(f, &imports, mozhi_backend_native::Target::LinuxArm64)
                    .unwrap()
                    .len()
            })
            .sum();
        println!(
            "{{\"workload\":\"{workload}\",\"arm64_code_bytes\":{code_bytes},\"executed\":false}}"
        );
        return;
    }
    let engine = Engine::new(mozhi_mzx::decode(&bytes).unwrap()).unwrap();
    let setup_s = start.elapsed().as_secs_f64();
    // Explicit allowed fuel budget for 10M iterations, NOT disabling accounting.
    // Expected counts assert every preexisting block tick is still present.
    let limits = || Limits {
        fuel: 100_000_000,
        ..Limits::default()
    };
    let check = |r: &mozhi_engine::Run| {
        assert_eq!(r.output, expected.as_bytes());
        assert_eq!(r.blocks, u64::from(n) * blocks_per_iteration + 3);
    };
    let start = Instant::now();
    let first = engine.run(limits()).unwrap();
    let first_s = start.elapsed().as_secs_f64();
    check(&first);
    let stats = engine.stats();
    let code_bytes: usize = stats.iter().map(|s| s.code_bytes).sum();
    let jit_ns: u64 = stats.iter().map(|s| s.compile_ns).sum();
    println!("{{\"version\":\"{}\",\"machine\":\"{}\",\"source\":{:?},\"expected\":{:?},\"setup_s\":{setup_s},\"first_s\":{first_s},\"jit_ns\":{jit_ns},\"code_bytes\":{code_bytes},\"mzx_bytes\":{},\"blocks\":{}}}",
        env!("CARGO_PKG_VERSION"), std::env::consts::ARCH, source, expected, bytes.len(), first.blocks);
    io::stdout().flush().unwrap();
    for line in io::stdin().lock().lines() {
        assert_eq!(line.unwrap(), "run");
        let start = Instant::now();
        let result = engine.run(limits()).unwrap();
        let elapsed = start.elapsed().as_secs_f64();
        check(&result);
        println!(
            "{{\"seconds\":{elapsed},\"output\":{:?},\"blocks\":{}}}",
            expected, result.blocks
        );
        io::stdout().flush().unwrap();
    }
    assert!(engine.stats().iter().all(|s| s.compilations == 1));
}
