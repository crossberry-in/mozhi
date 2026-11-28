//! In-process measurements, separate frontend/MZX/first-run/warm execution.
use mozhi_engine::{Engine, Limits};
use std::time::Instant;
fn seconds(start: Instant) -> f64 {
    start.elapsed().as_secs_f64()
}
fn main() {
    let n: u32 = std::env::args()
        .nth(1)
        .unwrap_or_else(|| "20000".into())
        .parse()
        .expect("iteration count");
    assert!(n <= 1_000_000, "bounded benchmark");
    let source = format!(
        "x=123456789 i=0 while i<{n} {{x=(x*1664525+1013904223)%4294967296 i=i+1}} echo(x)"
    );
    let mut expected = 123456789u32;
    for _ in 0..n {
        expected = expected.wrapping_mul(1664525).wrapping_add(1013904223);
    }
    let expected = format!("{expected}\n").into_bytes();
    let t = Instant::now();
    let m = mozhi_frontend::compile(&source).unwrap();
    let frontend = seconds(t);
    let t = Instant::now();
    let bytes = mozhi_mzx::encode(&m).unwrap();
    let serialize = seconds(t);
    let t = Instant::now();
    let m = mozhi_mzx::decode(&bytes).unwrap();
    let deserialize = seconds(t);
    let t = Instant::now();
    let engine = Engine::new(m).unwrap();
    let setup = seconds(t);
    let t = Instant::now();
    let first = engine.run(Limits::default()).unwrap();
    let first_run = seconds(t);
    assert_eq!(first.output, expected);
    let mut samples = Vec::new();
    for _ in 0..5 {
        let t = Instant::now();
        let r = engine.run(Limits::default()).unwrap();
        samples.push(seconds(t));
        assert_eq!(r.output, expected);
    }
    let s = engine.stats();
    let code_bytes: usize = s.iter().map(|s| s.code_bytes).sum();
    let compile_ns: u64 = s.iter().map(|s| s.compile_ns).sum();
    println!("{{\"iterations\":{n},\"frontend_s\":{frontend},\"serialize_s\":{serialize},\"deserialize_s\":{deserialize},\"engine_setup_s\":{setup},\"first_run_s\":{first_run},\"jit_compile_ns\":{compile_ns},\"warm_samples_s\":{samples:?},\"mzx_bytes\":{},\"code_bytes\":{code_bytes},\"verified_runs\":6}}",bytes.len());
}
