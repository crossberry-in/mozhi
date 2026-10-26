with open("bench_io_py.txt", "w") as f:
    i = 0
    while i < 2000:
        f.write("abcdefghij")
        i = i + 1
with open("bench_io_py.txt") as f:
    data = f.read()
print(len(data))
