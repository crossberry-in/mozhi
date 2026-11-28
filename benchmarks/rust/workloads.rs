use std::collections::HashMap;
use std::env;

fn add(a: i64, b: i64) -> i64 { (a + b) % 1_000_000_007 }
fn recurse(depth: i64, seed: i64) -> i64 {
    if depth <= 0 { return seed; }
    recurse(depth - 1, (seed + depth) % 65521)
}
fn main() {
    let args: Vec<_> = env::args().collect();
    let workload = &args[1];
    let n: i64 = args[2].parse().unwrap();
    let mut i = 0i64;
    let mut total = 0i64;
    match workload.as_str() {
        "startup" => {},
        "loops" => {
            while i < n { total += 1; i += 1; }
        },
        "arithmetic" => {
            while i < n { total = (total * 33 + i) % 1_000_000_007; i += 1; }
        },
        "calls" => {
            while i < n { total = add(total, i); i += 1; }
        },
        "recursion" => {
            while i < n { total = (total + recurse(8, i % 97)) % 1_000_000_007; i += 1; }
        },
        "arrays" => {
            let mut data = Vec::new();
            while i < 256 { data.push(0i64); i += 1; }
            i = 0;
            while i < n {
                let j = (i % 256) as usize;
                data[j] = (data[j] + i) % 1009;
                total = (total + data[j]) % 1_000_000_007;
                i += 1;
            }
        },
        "objects" => {
            let mut data = HashMap::from([("x", 1i64), ("y", 2i64)]);
            while i < n {
                let value = (data["x"] + data["y"] + i) % 1009;
                data.insert("x", value);
                total = (total + data["x"]) % 1_000_000_007;
                i += 1;
            }
        },
        "strings" => {
            let mut text = String::new();
            while i < n {
                text += "x";
                if text.len() == 64 { total += text.len() as i64; text = String::new(); }
                i += 1;
            }
            total += text.len() as i64;
        },
        "fibonacci" => {
            let (mut a, mut b) = (0i64, 1i64);
            while i < n {
                let next_value = (a + b) % 1_000_000_007;
                a = b; b = next_value; i += 1;
            }
            total = a;
        },
        "primes" => {
            let mut candidate = 2i64;
            while candidate <= n {
                let mut prime = true;
                let mut divisor = 2i64;
                while divisor * divisor <= candidate {
                    if candidate % divisor == 0 { prime = false; break; }
                    divisor += 1;
                }
                if prime { total += 1; }
                candidate += 1;
            }
        },
        "allocation" => {
            while i < n {
                let data = vec![i % 97, i % 89, i % 83];
                total = (total + data[0] + data[1] + data[2]) % 1_000_000_007;
                i += 1;
            }
        },
        "fileio" => {
            while i < n {
                std::fs::write("workload-io.txt", "abcdefghij").unwrap();
                total += std::fs::read_to_string("workload-io.txt").unwrap().len() as i64;
                i += 1;
            }
        },
        _ => panic!("unknown workload"),
    }
    println!("{}", total);
}
