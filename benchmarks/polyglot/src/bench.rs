fn main() {
    let n: i64 = 1_000_000;
    let mut i: i64 = 1;
    let mut total: i64 = 0;

    while i <= n {
        total += i;
        i += 1;
    }

    println!("{}", total);
}
