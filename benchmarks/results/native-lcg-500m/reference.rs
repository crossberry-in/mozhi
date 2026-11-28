fn main() {
    let mut x = 123456789u32;
    for _ in 0..500000000u64 {
        x = x.wrapping_mul(1664525).wrapping_add(1013904223);
    }
    println!("{}", x);
}
