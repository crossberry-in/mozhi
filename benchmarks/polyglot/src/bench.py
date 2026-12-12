# Python benchmark: same workload as bench.mz, bench.c and bench.rs
n = 1_000_000
i = 1
total = 0

while i <= n:
    total += i
    i += 1

print(total)
